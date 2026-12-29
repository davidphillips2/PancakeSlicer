#include "LiveLayer.hpp"

#include "ClipperUtils.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "GCode/SeamPlacer.hpp"
#include "Layer.hpp"
#include "Print.hpp"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace Slic3r {

namespace {

class FrameWriter
{
public:
    void byte(uint8_t value) { m_data.push_back(value); }
    void number(uint64_t value)
    {
        for (; value >= 0x80; value >>= 7)
            byte(uint8_t(value) | 0x80);
        byte(uint8_t(value));
    }
    void difference(int64_t value) { number((uint64_t(value) << 1) ^ uint64_t(value >> 63)); }
    void append(const FrameWriter &other) { m_data.insert(m_data.end(), other.m_data.begin(), other.m_data.end()); }
    std::string text() const
    {
        static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string       out;
        out.reserve((m_data.size() + 2) / 3 * 4);
        for (size_t i = 0; i < m_data.size(); i += 3) {
            const size_t   left = std::min<size_t>(3, m_data.size() - i);
            const uint32_t bits = uint32_t(m_data[i]) << 16 | (left > 1 ? uint32_t(m_data[i + 1]) << 8 : 0) | (left > 2 ? uint32_t(m_data[i + 2]) : 0);
            out += letters[bits >> 18];
            out += letters[bits >> 12 & 63];
            out += left > 1 ? letters[bits >> 6 & 63] : '=';
            out += left > 2 ? letters[bits & 63] : '=';
        }
        return out;
    }

private:
    std::vector<uint8_t> m_data;
};

int64_t micrometres(double millimetres) { return std::llround(millimetres * 1000.); }

struct PathWriter
{
    FrameWriter out;
    size_t      count = 0;
    double      z     = 0.;
    Vec3i64     last  = Vec3i64::Zero();

    void add(const ExtrusionEntity &entity, const Point &shift)
    {
        if (const auto *collection = dynamic_cast<const ExtrusionEntityCollection *>(&entity))
            for (const ExtrusionEntity *child : collection->entities)
                add(*child, shift);
        else if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(&entity))
            for (const ExtrusionPath &path : loop->paths)
                add_path(path, shift);
        else if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(&entity))
            for (const ExtrusionPath &path : multi->paths)
                add_path(path, shift);
        else if (const auto *path = dynamic_cast<const ExtrusionPath *>(&entity))
            add_path(*path, shift);
    }

    void add_path(const ExtrusionPath &path, const Point &shift)
    {
        if (path.polyline.points.size() < 2 || path.is_force_no_extrusion())
            return;
        ++count;
        out.byte(uint8_t(path.role()));
        out.number(uint64_t(std::max<int64_t>(0, micrometres(path.width))));
        out.number(uint64_t(std::max<int64_t>(0, micrometres(path.height))));
        out.number(path.polyline.points.size());
        for (const auto &point : path.polyline.points) {
            const Vec3i64 at(micrometres(unscale<double>(point.x() + shift.x())), micrometres(unscale<double>(point.y() + shift.y())),
                             micrometres(z + (path.z_contoured ? unscale<double>(point.z()) : 0.)));
            for (int axis = 0; axis < 3; ++axis)
                out.difference(at[axis] - last[axis]);
            last = at;
        }
    }
};

const Layer *layer_at(const PrintObject &object, double z)
{
    const Layer *found = nullptr;
    for (const Layer *layer : object.layers())
        if (layer->print_z <= z + 1e-3)
            found = layer;
    return found != nullptr && found->print_z > z - 1e-3 ? found : nullptr;
}

constexpr uint8_t FrameLayer = 1, FrameSeams = 2;
constexpr uint8_t WithSupport = 1, Settled = 2;

std::string layer_frame(const Print &print, double z, bool settled)
{
    PathWriter paths;
    paths.z = z;
    bool any = false;
    for (const PrintObject *object : print.objects()) {
        const Layer *layer = layer_at(*object, z);
        if (layer == nullptr)
            continue;
        any = true;
        for (const PrintInstance &instance : object->instances())
            for (const LayerRegion *region : layer->regions()) {
                paths.add(region->perimeters, instance.shift);
                paths.add(region->fills, instance.shift);
            }
    }
    if (settled)
        for (const PrintObject *object : print.objects())
            for (const SupportLayer *layer : object->support_layers())
                if (std::abs(layer->print_z - z) < 1e-3) {
                    any = true;
                    for (const PrintInstance &instance : object->instances())
                        paths.add(layer->support_fills, instance.shift);
                }
    if (!any)
        return {};
    FrameWriter out;
    out.byte(FrameLayer);
    out.byte(settled ? WithSupport | Settled : 0);
    out.number(uint64_t(micrometres(z)));
    out.number(paths.count);
    out.append(paths.out);
    return out.text();
}

std::string seams_frame(const Print &print)
{
    SeamPlacer placer;
    placer.init(print, [&print]() {
        if (print.canceled())
            throw CanceledException();
    });
    struct Seam
    {
        Point at;
        float width, height;
    };
    FrameWriter seams;
    size_t      count = 0;
    Vec3i64     last  = Vec3i64::Zero();
    for (const PrintObject *object : print.objects()) {
        const auto                     layers = object->layers();
        std::vector<std::vector<Seam>> found(layers.size());
        tbb::parallel_for(size_t(0), layers.size(), [&](size_t i) {
            const std::function<void(const ExtrusionEntity &)> visit = [&](const ExtrusionEntity &entity) {
                if (const auto *collection = dynamic_cast<const ExtrusionEntityCollection *>(&entity)) {
                    for (const ExtrusionEntity *child : collection->entities)
                        visit(*child);
                } else if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(&entity);
                           loop != nullptr && !loop->paths.empty() && std::any_of(loop->paths.begin(), loop->paths.end(), [](const ExtrusionPath &path) {
                               return path.role() == erExternalPerimeter;
                           })) {
                    ExtrusionLoop copy     = *loop;
                    float         overhang = 0.f;
                    placer.place_seam(layers[i], copy, Point(0, 0), overhang);
                    found[i].push_back({ copy.first_point(), copy.paths.front().width, copy.paths.front().height });
                }
            };
            for (const LayerRegion *region : layers[i]->regions())
                visit(region->perimeters);
        });
        for (size_t i = 0; i < layers.size(); ++i)
            for (const PrintInstance &instance : object->instances())
                for (const Seam &seam : found[i]) {
                    ++count;
                    const Vec3i64 at(micrometres(unscale<double>(seam.at.x() + instance.shift.x())),
                                     micrometres(unscale<double>(seam.at.y() + instance.shift.y())), micrometres(layers[i]->print_z));
                    for (int axis = 0; axis < 3; ++axis)
                        seams.difference(at[axis] - last[axis]);
                    last = at;
                    seams.number(uint64_t(std::max<int64_t>(0, micrometres(seam.width))));
                    seams.number(uint64_t(std::max<int64_t>(0, micrometres(seam.height))));
                }
    }
    FrameWriter out;
    out.byte(FrameSeams);
    out.byte(0);
    out.number(count);
    out.append(seams);
    return out.text();
}

void keep_surface_types(LayerRegion &region, const Surfaces &before)
{
    if (before.empty())
        return;
    const ExPolygons walls_left = to_expolygons(region.fill_surfaces.surfaces);
    ExPolygons       rest       = diff_ex(walls_left, to_expolygons(before));
    const float      reach      = float(3 * region.flow(frPerimeter).scaled_spacing());
    Surfaces         typed;
    for (const bool solid : { true, false })
        for (const Surface &surface : before) {
            if (surface.is_solid() != solid)
                continue;
            ExPolygons area = intersection_ex(walls_left, ExPolygons{ surface.expolygon });
            if (!rest.empty()) {
                const ExPolygons grown = intersection_ex(rest, offset_ex(surface.expolygon, reach));
                rest                   = diff_ex(rest, grown);
                append(area, grown);
                area = union_ex(area);
            }
            for (ExPolygon &part : area) {
                typed.push_back(surface);
                typed.back().expolygon = std::move(part);
            }
        }
    for (ExPolygon &part : rest)
        typed.emplace_back(stInternal, std::move(part));
    region.fill_surfaces.surfaces = std::move(typed);
}

}

double Print::skirt_top_z(const PrintObject &object) const
{
    if (this->has_infinite_skirt())
        return std::numeric_limits<double>::max();
    const auto   layers = object.layers();
    const size_t count  = std::min(layers.size(), size_t(std::max(1, m_config.skirt_height.value)));
    return count == 0 ? 0. : layers[count - 1]->print_z + EPSILON;
}

void Print::prepare_rerun()
{
    std::scoped_lock<std::mutex> lock(this->state_mutex());
    for (PrintObject *object : m_objects) {
        const auto half_done = [object](PrintObjectStep step) { return object->is_step_started_unguarded(step); };
        if (half_done(posSimplifyPath) || (object->need_z_contouring() && !object->is_step_done_unguarded(posContouring)))
            object->invalidate_step(posPerimeters);
        if (half_done(posIroning) || half_done(posSimplifyInfill))
            object->invalidate_step(posInfill);
        const double skirt_top = this->skirt_top_z(*object);
        if (half_done(posSimplifySupportPath) ||
            (!this->is_step_done_unguarded(psSkirtBrim) && object->is_step_done_unguarded(posSimplifySupportPath) &&
             (this->has_skirt() || this->has_infinite_skirt() || this->has_brim()) &&
             std::any_of(object->m_support_layers.begin(), object->m_support_layers.end(), [skirt_top](const SupportLayer *layer) {
                 return layer->print_z <= skirt_top && !layer->support_fills.empty() && layer->full_support_fills.empty();
             })))
            object->invalidate_step(posSupportMaterial);
        if (object->has_support_material() && !object->is_step_done_unguarded(posSupportMaterial) && object->is_step_done_unguarded(posSimplifyPath))
            object->invalidate_step(posPerimeters);
    }
    this->invalidate_step(psWipeTower);
    this->invalidate_step(psGCodeExport);
}

bool PrintObject::draft_layer(size_t index)
{
    if (!this->is_step_done(posSlice) || m_shared_object != nullptr || index >= m_layers.size())
        return false;
    for (size_t region = 0; region < this->num_printing_regions(); ++region) {
        const PrintRegionConfig &config = this->printing_region(region).config();
        if (is_octree_infill_pattern(config.sparse_infill_pattern.value) || config.sparse_infill_pattern.value == ipLightning ||
            config.infill_combination.value)
            return false;
    }
    Layer &layer = *m_layers[index];
    if (!this->is_step_done(posPerimeters)) {
        std::vector<Surfaces> before;
        for (const LayerRegion *region : layer.m_regions)
            before.push_back(region->fill_surfaces.surfaces);
        layer.restore_untyped_slices();
        layer.make_perimeters();
        for (size_t i = 0; i < layer.m_regions.size(); ++i)
            keep_surface_types(*layer.m_regions[i], before[i]);
    }
    layer.make_fills(nullptr, nullptr);
    return true;
}

std::string live_draft(Print &print, double z, const std::set<std::string> &changed)
{
    const auto done = [&print](PrintObjectStep step) {
        return std::all_of(print.objects().begin(), print.objects().end(), [step](const PrintObject *object) { return object->is_step_done(step); });
    };
    if (done(posInfill)) {
        const bool nearest = std::any_of(print.objects().begin(), print.objects().end(), [](const PrintObject *object) {
            return object->config().seam_position.value == spNearest;
        });
        return changed.count("seam_position") != 0 && !nearest ? seams_frame(print) : std::string();
    }
    if (!done(posSlice) || (!done(posPerimeters) && changed.count("sparse_infill_density") != 0))
        return {};
    for (size_t i = 0; i < print.objects().size(); ++i) {
        PrintObject &object = *print.get_object(i);
        if (object.is_step_done(posInfill))
            continue;
        if (const Layer *layer = layer_at(object, z)) {
            const auto   layers = object.layers();
            const size_t index  = size_t(std::find(layers.begin(), layers.end(), layer) - layers.begin());
            if (!object.draft_layer(index))
                return {};
        }
    }
    return layer_frame(print, z, false);
}

bool live_layers_ready(const Print &print)
{
    return !print.objects().empty() && std::all_of(print.objects().begin(), print.objects().end(), [](const PrintObject *object) {
        return object->is_step_done(posInfill) && object->is_step_done(posIroning) && object->is_step_done(posSupportMaterial);
    });
}

std::string live_layer(const Print &print, double z) { return layer_frame(print, z, true); }

bool live_setting(const std::string &key)
{
    static const std::set<std::string> settings = {
        "accel_to_decel_factor", "activate_air_filtration", "adaptive_layer_height_error", "alternate_extra_wall", "auxiliary_fan", "bottom_shell_layers",
        "bottom_solid_infill_flow_ratio", "bottom_surface_density", "bottom_surface_pattern", "brick_walls", "bridge_acceleration", "bridge_angle",
        "bridge_density", "bridge_flow", "bridge_line_width", "bridge_no_support", "bridge_speed", "brim_flow_ratio", "brim_object_gap", "build_plate_tilt_x",
        "build_plate_tilt_y", "close_fan_the_first_x_layers", "combine_brims", "counterbore_hole_bridging", "curr_bed_type", "default_acceleration",
        "default_jerk", "deretraction_speed", "detect_narrow_internal_solid_infill", "detect_overhang_wall", "detect_thin_wall", "disable_m73",
        "dont_filter_internal_bridges", "elefant_foot_compensation", "elefant_foot_layers_density", "enable_arc_fitting", "enable_extra_bridge_layer",
        "enable_overhang_bridge_fan", "enable_overhang_speed", "enable_pressure_advance", "enable_support", "enable_wrapping_detection", "exclude_object",
        "extruder_printable_height", "fan_kickstart", "fan_max_speed", "farthest_point_timelapse", "filament_cost", "filament_density", "filament_diameter",
        "filament_max_volumetric_speed", "filament_retract_lift_enforce", "filament_z_hop_types", "filter_out_gap_fill", "first_layer_holes_last",
        "gap_fill_target", "gap_infill_speed", "gcode_flavor", "gcode_label_objects", "gentle_slow_layers", "grip_ribs", "gyroid_optimized",
        "hole_to_polyhole", "independent_support_layer_height", "infill_anchor", "infill_direction", "infill_wall_overlap", "initial_layer_acceleration",
        "initial_layer_infill_speed", "initial_layer_jerk", "initial_layer_line_width", "initial_layer_min_bead_width", "initial_layer_print_height",
        "initial_layer_speed", "initial_layer_travel_acceleration", "initial_layer_travel_speed", "inner_wall_acceleration", "inner_wall_jerk",
        "inner_wall_line_width", "internal_bridge_angle", "internal_bridge_density", "internal_bridge_fan_speed", "internal_bridge_flow",
        "internal_bridge_speed", "internal_solid_infill_acceleration", "internal_solid_infill_line_width", "internal_solid_infill_pattern",
        "internal_solid_infill_speed", "ironing_angle", "ironing_angle_fixed", "ironing_fan_speed", "ironing_flow", "ironing_inset", "ironing_pattern",
        "ironing_spacing", "ironing_speed", "ironing_type", "is_infill_first", "join_hole_walls", "layer_height", "line_width", "lines_follow_bands",
        "loop_pile", "machine_max_acceleration_e", "machine_max_acceleration_retracting", "machine_max_acceleration_z", "machine_max_jerk_e",
        "machine_max_jerk_z", "machine_max_speed_e", "machine_max_speed_z", "make_overhang_printable", "max_layer_height", "max_layer_time_change",
        "max_overhang_speed_recovery", "max_volumetric_extrusion_rate_slope", "min_bead_width", "minimum_sparse_infill_area", "nozzle_diameter",
        "nozzle_temperature", "nozzle_temperature_initial_layer", "only_one_wall_first_layer", "only_one_wall_top", "outer_wall_acceleration",
        "outer_wall_jerk", "outer_wall_line_width", "overhang_1_4_speed", "overhang_2_4_speed", "overhang_4_4_speed", "overhang_layer_contact",
        "overhang_reverse", "precise_outer_wall", "prime_on_landing", "print_flow_ratio", "print_order", "print_sequence", "raft_first_layer_density",
        "raft_first_layer_expansion", "raft_layers", "reduce_crossing_wall", "reduce_infill_retraction", "reinforce_feet", "reinforce_holes", "resolution",
        "retract_after_wipe", "retract_before_wipe", "retract_lift_above", "retract_lift_below", "retract_lift_enforce", "retract_when_changing_layer",
        "retraction_length", "retraction_minimum_travel", "retraction_speed", "role_based_wipe_speed", "round_coarse_curves", "seal_floor_edges", "seam_gap",
        "seam_position", "seam_slope_type", "short_strings", "skirt_loops", "skirt_start_angle", "slice_closing_radius", "slicing_mode",
        "slowdown_for_curled_perimeters", "small_area_infill_flow_compensation", "small_perimeter_threshold", "small_support_perimeter_threshold",
        "solid_infill_direction", "sparse_infill_acceleration", "sparse_infill_density", "sparse_infill_line_width", "sparse_infill_pattern",
        "sparse_infill_smooth_factor", "staggered_inner_seams", "support_angle", "support_base_pattern", "support_base_pattern_spacing",
        "support_bottom_interface_spacing", "support_bottom_z_distance", "support_critical_regions_only", "support_expansion",
        "support_interface_bottom_layers", "support_interface_cross", "support_interface_filament", "support_interface_loop_pattern",
        "support_interface_pattern", "support_interface_spacing", "support_interface_speed", "support_interface_top_layers", "support_ironing",
        "support_line_width", "support_material_interface_fan_speed", "support_object_first_layer_gap", "support_object_xy_distance",
        "support_on_build_plate_only", "support_remaining_areas_after_wave_overhangs", "support_remove_small_overhang", "support_speed", "support_strips",
        "support_style", "support_threshold_angle", "support_threshold_overlap", "support_top_z_distance", "support_type", "thick_bridges",
        "thick_internal_bridges", "time_cost", "timelapse_type", "top_bottom_infill_wall_overlap", "top_shell_layers", "top_shell_thickness",
        "top_solid_infill_flow_ratio", "top_surface_acceleration", "top_surface_density", "top_surface_expansion", "top_surface_jerk",
        "top_surface_line_width", "top_surface_pattern", "top_surface_speed", "top_texture", "tpms_adaptive", "travel_acceleration", "travel_slope",
        "travel_speed", "travel_speed_z", "tree_support_angle_slow", "tree_support_branch_diameter_angle", "tree_support_branch_diameter_organic",
        "tree_support_tip_diameter", "tree_support_top_rate", "tree_support_wall_count", "unsupported_wall_last", "use_firmware_retraction", "wall_direction",
        "wall_generator", "wall_loops", "wall_maximum_deviation", "wall_maximum_resolution", "wall_sequence", "wall_transition_angle",
        "wall_transition_length", "wave_overhang_floor_layers", "wave_overhang_floor_perimeter_speed", "wave_overhang_floor_use_hilbert",
        "wave_overhang_flow_mm3_per_mm", "wave_overhang_line_spacing", "wave_overhang_max_iterations", "wave_overhang_outer_perimeters",
        "wave_overhang_pattern", "wave_overhang_perimeter_overlap", "wave_overhang_perimeter_speed", "wave_overhang_print_speed", "wave_overhangs",
        "wave_overhangs_instead_of_bridges", "wipe", "wipe_before_external_loop", "wipe_distance", "wipe_inward", "wipe_on_loops", "xy_contour_compensation",
        "xy_hole_compensation", "z_hop", "z_hop_types", "z_offset", "z_rivets", "zaa_enabled"
    };
    return settings.count(key) != 0;
}

}
