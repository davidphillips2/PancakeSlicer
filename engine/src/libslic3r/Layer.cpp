#include "Layer.hpp"
#include "PackedLayer.hpp"
#include "Nonplanar/ClipMemo.hpp"
#include "ClipperUtils.hpp"
#include "Polygon.hpp"
#include "Point.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntity.hpp"
#include "Exception.hpp"
#include "Flow.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "SharedWalls.hpp"
#include "ShortestPath.hpp"
#include "SVG.hpp"
#include "BoundingBox.hpp"
#include "Surface.hpp"
#include "libslic3r.h"
#include "Utils.hpp"

#include <algorithm>
#include <boost/log/trivial.hpp>
#include <vector>
#include <cstddef>
#include <utility>
#include <cassert>
#include <cmath>
#include <map>
#include "Config.hpp"
#include "MultiMaterialSegmentation.hpp"
#include "ObjectID.hpp"

namespace Slic3r {

Layer::~Layer()
{
    this->lower_layer = this->upper_layer = nullptr;
    for (LayerRegion *region : m_regions)
        delete region;
    m_regions.clear();
}

template<class... Containers> static void free_all(Containers &...containers)
{
    (Containers().swap(containers), ...);
}

void Layer::clear_parts(int parts)
{
    if (parts & Slices)
        free_all(lslices, lslices_bboxes, curled_lines, zaa_flat_tops);
    for (LayerRegion *region : m_regions) {
        if (parts & Slices)
            free_all(region->slices.surfaces, region->fill_surfaces.surfaces, region->raw_slices);
        const auto free_paths = [](ExtrusionEntityCollection &paths) {
            paths.clear();
            free_all(paths.entities);
        };
        if (parts & Walls)
            free_paths(region->perimeters);
        if (parts & Infill) {
            free_paths(region->fills);
            free_paths(region->thin_fills);
        }
    }
}

void Layer::release_sliced()
{
    free_all(lslices_extrudable, sharp_tails, sharp_tails_height, cantilevers);
    for (LayerRegion *region : m_regions)
        free_all(region->fill_expolygons, region->fill_no_overlap_expolygons, region->unsupported_bridge_edges, region->wall_strips);
}

void Layer::release_printed()
{
    this->clear_parts(Everything);
    this->release_sliced();
    free_all(lslices_separated_component_ids, region_slices_before_nonplanar, lslices_before_nonplanar);
    m_packed.reset();
}

void Layer::pack()
{
    if (m_packed || lower_layer == nullptr)
        return;
    auto packed = std::make_shared<PackedLayer>();
    if (!packed->pack(*this))
        return;
    for (LayerRegion *region : m_regions) {
        region->m_packed_perimeters = !region->perimeters.empty();
        region->m_packed_fills      = !region->fills.empty();
    }
    this->clear_parts(Everything);
    m_packed = std::move(packed);
}

void Layer::unpack()
{
    const std::shared_ptr<PackedLayer> packed = std::atomic_load(&m_packed);
    if (!packed)
        return;
    std::lock_guard<std::mutex> lock(packed->mutex);
    if (!std::atomic_load(&m_packed))
        return;
    packed->unpack_slices(*this);
    packed->unpack_walls(*this);
    packed->unpack_infill(*this);
    for (LayerRegion *region : m_regions)
        region->m_packed_perimeters = region->m_packed_fills = false;
    std::atomic_store(&m_packed, std::shared_ptr<PackedLayer>());
}

LoadedLayer::LoadedLayer(const Layer &layer, Layer::Parts parts) : m_layer(const_cast<Layer &>(layer)), m_parts(layer.m_packed ? parts : 0)
{
    if (m_parts == 0)
        return;
    PackedLayer &packed = *m_layer.m_packed;
    std::lock_guard<std::mutex> lock(packed.mutex);
    if ((m_parts & Layer::Slices) && packed.loads[0]++ == 0)
        packed.unpack_slices(m_layer);
    if ((m_parts & Layer::Walls) && packed.loads[1]++ == 0)
        packed.unpack_walls(m_layer);
    if ((m_parts & Layer::Infill) && packed.loads[2]++ == 0)
        packed.unpack_infill(m_layer);
}

LoadedLayer::~LoadedLayer()
{
    if (m_parts == 0)
        return;
    PackedLayer &packed = *m_layer.m_packed;
    std::lock_guard<std::mutex> lock(packed.mutex);
    int unused = 0;
    for (size_t i = 0; i < packed.loads.size(); ++i)
        if ((m_parts >> i & 1) && --packed.loads[i] == 0)
            unused |= 1 << i;
    m_layer.clear_parts(unused);
}

void SupportLayer::release_printed()
{
    Layer::release_printed();
    support_fills = ExtrusionEntityCollection();
    free_all(support_islands, support_fills.entities, base_areas);
}

bool Layer::empty() const
{
	for (const LayerRegion *layerm : m_regions)
        if (layerm != nullptr && ! layerm->slices.empty())
            return false;
    return true;
}

LayerRegion* Layer::add_region(const PrintRegion *print_region)
{
    m_regions.emplace_back(new LayerRegion(this, print_region));
    return m_regions.back();
}

void Layer::make_slices()
{
    ExPolygons slices;
    if (m_regions.size() == 1) {
        slices = to_expolygons(m_regions.front()->slices.surfaces);
    } else {
        Polygons slices_p;
        for (LayerRegion *layerm : m_regions)
            polygons_append(slices_p, to_polygons(layerm->slices.surfaces));
        slices = union_safety_offset_ex(slices_p);
    }

    this->lslices.clear();
    this->lslices.reserve(slices.size());

    Points ordering_points;
    ordering_points.reserve(slices.size());
    for (const ExPolygon &ex : slices)
        ordering_points.push_back(ex.contour.first_point());

    std::vector<Points::size_type> order = chain_points(ordering_points);

    for (size_t i : order)
        this->lslices.emplace_back(std::move(slices[i]));
}

static inline bool layer_needs_raw_backup(const Layer *layer)
{
    return true;
}

void Layer::backup_untyped_slices()
{
    if (layer_needs_raw_backup(this)) {
        for (LayerRegion *layerm : m_regions)
            layerm->raw_slices = to_expolygons(layerm->slices.surfaces);
    } else {
        assert(m_regions.size() == 1);
        m_regions.front()->raw_slices.clear();
    }
}

void Layer::restore_untyped_slices()
{
    if (layer_needs_raw_backup(this)) {
        for (LayerRegion *layerm : m_regions)
            layerm->slices.set(layerm->raw_slices, stInternal);
    } else {
        assert(m_regions.size() == 1);
        m_regions.front()->slices.set(this->lslices, stInternal);
    }
}

void Layer::restore_untyped_slices_no_extra_perimeters()
{
    if (layer_needs_raw_backup(this)) {
        for (LayerRegion *layerm : m_regions)
            	layerm->slices.set(layerm->raw_slices, stInternal);
    } else {
    	assert(m_regions.size() == 1);
    	LayerRegion *layerm = m_regions.front();
        	layerm->slices.set(this->lslices, stInternal);
    }
}

ExPolygons Layer::merged(float offset_scaled) const
{
	assert(offset_scaled >= 0.f);
	float offset_scaled2 = 0;
	if (offset_scaled == 0.f) {
		offset_scaled  = float(  EPSILON);
		offset_scaled2 = float(- EPSILON);
    }
    Polygons polygons;
	for (LayerRegion *layerm : m_regions) {
		const PrintRegionConfig &config = layerm->region().config();
		if (config.bottom_shell_layers > 0 || config.top_shell_layers > 0 || config.sparse_infill_density > 0. || config.wall_loops > 0)
			append(polygons, offset(layerm->slices.surfaces, offset_scaled));
	}
    ExPolygons out = union_ex(polygons);
	if (offset_scaled2 != 0.f)
		out = offset_ex(out, offset_scaled2);
    return out;
}

bool Layer::is_perimeter_compatible(const Print& print, const PrintRegion& a, const PrintRegion& b)
{
    const PrintRegionConfig& config       = a.config();
    const PrintRegionConfig& other_config = b.config();

        return config.outer_wall_filament_id       == other_config.outer_wall_filament_id
		&& config.inner_wall_filament_id       == other_config.inner_wall_filament_id
		&& config.wall_loops                  == other_config.wall_loops
		&& config.wall_sequence               == other_config.wall_sequence
		&& config.is_infill_first             == other_config.is_infill_first
		&& config.inner_wall_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id)) == other_config.inner_wall_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id))
		&& config.outer_wall_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id)) == other_config.outer_wall_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id))
		&& config.small_perimeter_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id)) == other_config.small_perimeter_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id))
		&& config.small_support_perimeter_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id)) == other_config.small_support_perimeter_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id))
        && config.gap_infill_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id)) == other_config.gap_infill_speed.get_at(print.get_extruder_id(config.outer_wall_filament_id))
        && config.filter_out_gap_fill.value == other_config.filter_out_gap_fill.value
        && config.loop_pile                      == other_config.loop_pile
        && config.loop_pile_length               == other_config.loop_pile_length
        && config.loop_pile_pitch                == other_config.loop_pile_pitch
        && config.loop_pile_layer_interval       == other_config.loop_pile_layer_interval
        && config.loop_pile_speed                == other_config.loop_pile_speed
        && config.loop_pile_fan_speed            == other_config.loop_pile_fan_speed
		&& config.detect_overhang_wall                   == other_config.detect_overhang_wall
		&& config.unsupported_wall_last                  == other_config.unsupported_wall_last
		&& config.overhang_reverse                       == other_config.overhang_reverse
		&& config.overhang_reverse_threshold             == other_config.overhang_reverse_threshold
		&& config.wall_direction                         == other_config.wall_direction
		&& config.opt_serialize("inner_wall_line_width") == other_config.opt_serialize("inner_wall_line_width")
		&& config.opt_serialize("outer_wall_line_width") == other_config.opt_serialize("outer_wall_line_width")
		&& config.detect_thin_wall                  == other_config.detect_thin_wall
		&& config.fine_detail_walls                 == other_config.fine_detail_walls
		&& config.infill_wall_overlap              == other_config.infill_wall_overlap
        && config.top_bottom_infill_wall_overlap              == other_config.top_bottom_infill_wall_overlap
        && config.only_one_wall_first_layer == other_config.only_one_wall_first_layer
        && config.only_one_wall_top         == other_config.only_one_wall_top
        && config.min_width_top_surface     == other_config.min_width_top_surface
        && config.seam_slope_type         == other_config.seam_slope_type
        && config.seam_slope_conditional == other_config.seam_slope_conditional
        && config.scarf_angle_threshold  == other_config.scarf_angle_threshold
        && config.scarf_overhang_threshold  == other_config.scarf_overhang_threshold
        && config.scarf_joint_speed       == other_config.scarf_joint_speed
        && config.scarf_joint_flow_ratio       == other_config.scarf_joint_flow_ratio
        && config.seam_slope_start_height == other_config.seam_slope_start_height
        && config.seam_slope_entire_loop  == other_config.seam_slope_entire_loop
        && config.seam_slope_min_length   == other_config.seam_slope_min_length
        && config.seam_slope_steps        == other_config.seam_slope_steps
        && config.seam_slope_inner_walls  == other_config.seam_slope_inner_walls;
}

SurfaceCollection reach_neighbours(const Layer &layer, const LayerRegionPtrs &group, const SurfaceCollection &slices)
{
    Polygons neighbours;
    for (const LayerRegion *other : layer.regions())
        if (std::find(group.begin(), group.end(), other) == group.end())
            polygons_append(neighbours, to_polygons(other->slices.surfaces));
    if (neighbours.empty())
        return slices;
    const Flow        flow  = group.front()->flow(frExternalPerimeter);
    const float       reach = 0.5f * float(flow.scaled_width() - flow.scaled_spacing());
    SurfaceCollection out;
    for (const Surface &surface : slices.surfaces) {
        const Polygons nearby = ClipperUtils::clip_clipper_polygons_with_subject_bbox(neighbours, get_extents(surface.expolygon).inflated(scale_(1.)));
        Polygons       grown  = intersection(offset(surface.expolygon, reach), nearby);
        if (surface.is_nonplanar() || grown.empty()) {
            out.surfaces.emplace_back(surface);
            continue;
        }
        append(grown, to_polygons(surface.expolygon));
        out.append(union_safety_offset_ex(grown), surface);
    }
    return out;
}

void Layer::make_perimeters()
{
    BOOST_LOG_TRIVIAL(trace) << "Generating perimeters for layer " << this->id();

    const auto clear_generated_extrusions = [](LayerRegion *layer_region) {
        layer_region->perimeters.clear();
        layer_region->fills.clear();
        layer_region->thin_fills.clear();
    };

    std::vector<unsigned char> done(m_regions.size(), false);
    share_walls(*this, done);

    for (LayerRegionPtrs::iterator layerm = m_regions.begin(); layerm != m_regions.end(); ++ layerm)
    	if ((*layerm)->slices.empty()) {
 			(*layerm)->perimeters.clear();
 			(*layerm)->fills.clear();
 			(*layerm)->thin_fills.clear();
    	} else {
	        size_t region_id = layerm - m_regions.begin();
	        if (done[region_id])
	            continue;
	        BOOST_LOG_TRIVIAL(trace) << "Generating perimeters for layer " << this->id() << ", region " << region_id;
	        done[region_id] = true;
	        const PrintRegion &this_region = (*layerm)->region();

	        LayerRegionPtrs layerms;
	        layerms.push_back(*layerm);
	        for (LayerRegionPtrs::const_iterator it = layerm + 1; it != m_regions.end(); ++it)
	            if (! (*it)->slices.empty()) {
		            LayerRegion* other_layerm = *it;
		            const PrintRegion &other_region = other_layerm->region();
                    if (this_region.gradient_volume_id() != other_region.gradient_volume_id())
                        continue;
                    if (is_perimeter_compatible(*m_object->print(), this_region, other_region))
                    {
                        clear_generated_extrusions(other_layerm);
                        layerms.push_back(other_layerm);
                        done[it - m_regions.begin()] = true;
                    }
		        }

	        if (layerms.size() == 1) {
	            (*layerm)->fill_surfaces.surfaces.clear();
                (*layerm)->fill_no_overlap_expolygons.clear();
                (*layerm)->make_perimeters(reach_neighbours(*this, {*layerm}, (*layerm)->slices), {*layerm}, &(*layerm)->fill_surfaces, &(*layerm)->fill_no_overlap_expolygons);
	            (*layerm)->fill_expolygons = to_expolygons((*layerm)->fill_surfaces.surfaces);
	        } else {
	            clear_generated_extrusions(*layerm);

	            SurfaceCollection new_slices;
	            LayerRegion *layerm_config = layerms.front();
	            {
	                std::map<unsigned short, Surfaces> slices;
	                for (LayerRegion *layerm : layerms) {
	                    for (const Surface &surface : layerm->slices.surfaces)
	                        slices[surface.extra_perimeters].emplace_back(surface);
	                    if (layerm->region().config().sparse_infill_density > layerm_config->region().config().sparse_infill_density)
	                    	layerm_config = layerm;
	                }
	                for (std::pair<const unsigned short,Surfaces> &surfaces_with_extra_perimeters : slices)
	                    new_slices.append(offset_ex(surfaces_with_extra_perimeters.second, ClipperSafetyOffset), surfaces_with_extra_perimeters.second.front());
	            }

	            SurfaceCollection fill_surfaces;
                ExPolygons fill_no_overlap;
	            layerm_config->make_perimeters(reach_neighbours(*this, layerms, new_slices), layerms, &fill_surfaces, &fill_no_overlap);

	            if (!fill_surfaces.surfaces.empty()) {
	                for (LayerRegionPtrs::iterator l = layerms.begin(); l != layerms.end(); ++l) {
	                    ExPolygons expp = intersection_ex(fill_surfaces.surfaces, (*l)->slices.surfaces);
	                    (*l)->fill_expolygons = expp;
	                    (*l)->fill_surfaces.set(std::move(expp), fill_surfaces.surfaces.front());
                        (*l)->fill_no_overlap_expolygons = intersection_ex((*l)->slices.surfaces, fill_no_overlap);
	                }

	                if (layerm_config->region().config().counterbore_hole_bridging.value != chbNone) {
	                    Polygons all_region_slices_p;
	                    for (LayerRegion *l : layerms)
	                        polygons_append(all_region_slices_p, to_polygons(l->slices.surfaces));
	                    ExPolygons extra_fill = diff_ex(fill_surfaces.surfaces, all_region_slices_p, ApplySafetyOffset::Yes);
	                    if (!extra_fill.empty()) {
	                        append(layerms.front()->fill_expolygons, extra_fill);
	                        layerms.front()->fill_expolygons = union_ex(layerms.front()->fill_expolygons);
	                        layerms.front()->fill_surfaces.append(std::move(extra_fill), fill_surfaces.surfaces.front());
	                    }
	                }
	            }
	        }
	    }
    BOOST_LOG_TRIVIAL(trace) << "Generating perimeters for layer " << this->id() << " - Done";
}

void Layer::export_region_slices_to_svg(const char *path) const
{
    BoundingBox bbox;
    for (const auto *region : m_regions)
        for (const auto &surface : region->slices.surfaces)
            bbox.merge(get_extents(surface.expolygon));
    Point legend_size = export_surface_type_legend_to_svg_box_size();
    Point legend_pos(bbox.min(0), bbox.max(1));
    bbox.merge(Point(std::max(bbox.min(0) + legend_size(0), bbox.max(0)), bbox.max(1) + legend_size(1)));

    SVG svg(path, bbox);
    const float transparency = 0.5f;
    for (const auto *region : m_regions)
        for (const auto &surface : region->slices.surfaces)
            svg.draw(surface.expolygon, surface_type_to_color_name(surface.surface_type), transparency);
    export_surface_type_legend_to_svg(svg, legend_pos);
    svg.Close();
}

void Layer::export_region_slices_to_svg_debug(const char *name) const
{
    static size_t idx = 0;
    this->export_region_slices_to_svg(debug_out_path("Layer-slices-%s-%d.svg", name, idx ++).c_str());
}

void Layer::export_region_fill_surfaces_to_svg(const char *path) const
{
    BoundingBox bbox;
    for (const auto *region : m_regions)
        for (const auto &surface : region->slices.surfaces)
            bbox.merge(get_extents(surface.expolygon));
    Point legend_size = export_surface_type_legend_to_svg_box_size();
    Point legend_pos(bbox.min(0), bbox.max(1));
    bbox.merge(Point(std::max(bbox.min(0) + legend_size(0), bbox.max(0)), bbox.max(1) + legend_size(1)));

    SVG svg(path, bbox);
    const float transparency = 0.5f;
    for (const auto *region : m_regions)
        for (const auto &surface : region->slices.surfaces)
            svg.draw(surface.expolygon, surface_type_to_color_name(surface.surface_type), transparency);
    export_surface_type_legend_to_svg(svg, legend_pos);
    svg.Close();
}

void Layer::simplify_support_entity_collection(ExtrusionEntityCollection* entity_collection)
{
    for (size_t i = 0; i < entity_collection->entities.size(); i++) {
        if (ExtrusionEntityCollection* collection = dynamic_cast<ExtrusionEntityCollection*>(entity_collection->entities[i]))
            this->simplify_support_entity_collection(collection);
        else if (ExtrusionPath* path = dynamic_cast<ExtrusionPath*>(entity_collection->entities[i]))
            this->simplify_support_path(path);
        else if (ExtrusionMultiPath* multipath = dynamic_cast<ExtrusionMultiPath*>(entity_collection->entities[i]))
            this->simplify_support_multi_path(multipath);
        else if (ExtrusionLoop* loop = dynamic_cast<ExtrusionLoop*>(entity_collection->entities[i]))
            this->simplify_support_loop(loop);
        else
            throw Slic3r::InvalidArgument("Invalid extrusion entity supplied to simplify_support_entity_collection()");
    }
}

static void round_support_pass(ExtrusionPath &path, double min_turn, double max_turn, double max_shift, double min_edge,
                               const Point *prev_pt, const Point *next_pt)
{
    const Points3 &points = path.polyline.points;
    const size_t   n      = points.size();
    if (n < 2)
        return;
    const bool closed = n >= 4 && points.front() == points.back();
    if (!closed && n < 3 && (prev_pt == nullptr || next_pt == nullptr))
        return;

    std::vector<double> turns(n, 0.);
    auto turn_angle = [](const Point &p0, const Point &p1, const Point &p2) {
        const Vec2d in  = (p1 - p0).cast<double>();
        const Vec2d out = (p2 - p1).cast<double>();
        if (in.squaredNorm() < 1. || out.squaredNorm() < 1.)
            return 0.;
        return std::atan2(cross2(in, out), in.dot(out));
    };
    for (size_t i = 1; i + 1 < n; ++i)
        turns[i] = turn_angle(points[i - 1].to_point(), points[i].to_point(), points[i + 1].to_point());
    if (closed) {
        turns[0] = turn_angle(points[n - 2].to_point(), points[0].to_point(), points[1].to_point());
        turns[n - 1] = turns[0];
    } else {
        if (prev_pt != nullptr)
            turns[0] = turn_angle(*prev_pt, points[0].to_point(), points[1].to_point());
        if (next_pt != nullptr)
            turns[n - 1] = turn_angle(points[n - 2].to_point(), points[n - 1].to_point(), *next_pt);
    }

    Points3 rounded;
    rounded.reserve(n * 2);
    rounded.emplace_back(points.front());
    bool changed = false;
    for (size_t i = 1; i < n; ++i) {
        const double before = turns[i - 1];
        const double after  = turns[i];
        if (before * after > 0. && std::min(std::abs(before), std::abs(after)) > min_turn &&
            std::max(std::abs(before), std::abs(after)) < max_turn) {
            const Vec2d  a     = points[i - 1].to_point().cast<double>();
            const Vec2d  edge  = points[i].to_point().cast<double>() - a;
            const double len   = edge.norm();
            const double bulge = 0.25 * (std::tan(0.25 * before) + std::tan(0.25 * after));
            if (len > min_edge && std::abs(bulge) * len < max_shift) {
                const Vec2d middle = a + 0.5 * edge + bulge * Vec2d(edge.y(), -edge.x());
                rounded.emplace_back(coord_t(std::llround(middle.x())), coord_t(std::llround(middle.y())), (points[i - 1].z() + points[i].z()) / 2);
                changed = true;
            }
        }
        rounded.emplace_back(points[i]);
    }
    if (changed)
        path.polyline.points = std::move(rounded);
}

static bool can_round_support(const ExtrusionPath &path)
{
    return path.role() == erSupportMaterial && !path.z_contoured && !path.nonplanar_source;
}

static void round_support_facets(ExtrusionPath &path, const Point *prev_pt = nullptr, const Point *next_pt = nullptr)
{
    if (!can_round_support(path))
        return;
    constexpr double deg = PI / 180.;
    round_support_pass(path, 5.5 * deg, 42. * deg, scale_(0.05), scale_(0.12), prev_pt, next_pt);
    round_support_pass(path, 9.0 * deg, 26. * deg, scale_(0.025), scale_(0.12), prev_pt, next_pt);
}

static void round_support_paths(ExtrusionPaths &paths, bool is_loop)
{
    const size_t m = paths.size();
    if (m == 0)
        return;
    if (m == 1) {
        round_support_facets(paths[0]);
        return;
    }
    std::vector<Point> prev_pts(m), next_pts(m);
    std::vector<bool>  has_prev(m, false), has_next(m, false);
    for (size_t i = 0; i < m; ++i) {
        if (!can_round_support(paths[i]) || paths[i].polyline.points.size() < 2)
            continue;
        if (i > 0 || is_loop) {
            const ExtrusionPath &prev = paths[i > 0 ? i - 1 : m - 1];
            if (can_round_support(prev) && prev.polyline.points.size() >= 2 &&
                prev.polyline.points.back().to_point() == paths[i].polyline.points.front().to_point()) {
                prev_pts[i] = prev.polyline.points[prev.polyline.points.size() - 2].to_point();
                has_prev[i] = true;
            }
        }
        if (i + 1 < m || is_loop) {
            const ExtrusionPath &next = paths[i + 1 < m ? i + 1 : 0];
            if (can_round_support(next) && next.polyline.points.size() >= 2 &&
                next.polyline.points.front().to_point() == paths[i].polyline.points.back().to_point()) {
                next_pts[i] = next.polyline.points[1].to_point();
                has_next[i] = true;
            }
        }
    }
    for (size_t i = 0; i < m; ++i)
        round_support_facets(paths[i], has_prev[i] ? &prev_pts[i] : nullptr, has_next[i] ? &next_pts[i] : nullptr);
}

void Layer::simplify_support_path(ExtrusionPath * path)
{
    const auto &print_config = this->object()->print()->config();
    const bool spiral_mode = print_config.spiral_mode;
    const bool enable_arc_fitting = print_config.enable_arc_fitting;
    const auto scaled_resolution = scaled<double>(print_config.resolution.value);

    if (enable_arc_fitting &&
        !spiral_mode) {
        path->simplify_by_fitting_arc(SCALED_SUPPORT_RESOLUTION);
    } else {
        path->simplify(scaled_resolution);
        round_support_facets(*path);
    }
}
void Layer::simplify_support_multi_path(ExtrusionMultiPath* multipath)
{
    const auto &print_config = this->object()->print()->config();
    const bool spiral_mode = print_config.spiral_mode;
    const bool enable_arc_fitting = print_config.enable_arc_fitting;
    const auto scaled_resolution = scaled<double>(print_config.resolution.value);

    for (size_t i = 0; i < multipath->paths.size(); ++i) {
        if (enable_arc_fitting &&
            !spiral_mode) {
            multipath->paths[i].simplify_by_fitting_arc(SCALED_SUPPORT_RESOLUTION);
        } else {
            multipath->paths[i].simplify(scaled_resolution);
        }
    }
    if (!enable_arc_fitting || spiral_mode)
        round_support_paths(multipath->paths, false);
}
void Layer::simplify_support_loop(ExtrusionLoop* loop)
{
    const auto &print_config = this->object()->print()->config();
    const bool spiral_mode = print_config.spiral_mode;
    const bool enable_arc_fitting = print_config.enable_arc_fitting;
    const auto scaled_resolution = scaled<double>(print_config.resolution.value);

    for (size_t i = 0; i < loop->paths.size(); ++i) {
        if (enable_arc_fitting &&
            !spiral_mode) {
            loop->paths[i].simplify_by_fitting_arc(SCALED_SUPPORT_RESOLUTION);
        } else {
            loop->paths[i].simplify(scaled_resolution);
        }
    }
    if (!enable_arc_fitting || spiral_mode)
        round_support_paths(loop->paths, true);
}

void Layer::export_region_fill_surfaces_to_svg_debug(const char *name) const
{
    static size_t idx = 0;
    this->export_region_fill_surfaces_to_svg(debug_out_path("Layer-fill_surfaces-%s-%d.svg", name, idx ++).c_str());
}

coordf_t Layer::get_sparse_infill_max_void_area()
{
    double max_void_area = 0.;
    for (auto layerm : m_regions) {
        Flow flow = layerm->flow(frInfill);
        const PrintRegionConfig &config = layerm->region().config();
        float density = config.sparse_infill_density;
        InfillPattern pattern = config.sparse_infill_pattern;
        if (density == 0.)
            return -1;
        if (density < 100.f && config.tpms_adaptive != TpmsAdaptiveMode::Disabled && is_tpms_adaptive_pattern(pattern))
            density = std::min(density, std::max(1.f, float(config.tpms_interior_density)));

        double spacing = flow.scaled_spacing() * (100 - density) / density;
        switch (pattern) {
            case ipConcentric:
            case ipSpiralInset:
            case ipRectilinear:
            case ipLine:
            case ipGyroid:
            case ipTpmsD:
            case ipTpmsFK:
            case ipAlignedRectilinear:
            case ipOctagramSpiral:
            case ipHilbertCurve:
            case ipLateralHoneycomb:
            case ip3DHoneycomb:
            case ipArchimedeanChords:
                max_void_area = std::max(max_void_area, spacing * spacing);
                break;
            case ipGrid:
            case ipFastGrid:
            case ipLateralLattice:
            case ipHoneycomb:
            case ipLightning:
            case ipOpenFlow:
                max_void_area = std::max(max_void_area, 4.0 * spacing * spacing);
                break;
            case ipCubic:
            case ipAdaptiveCubic:
            case ipTriangles:
            case ipAdaptiveTriangles:
            case ipStaggeredTriangles:
            case ipStars:
            case ipSupportCubic:
            case ipOneStroke:
                max_void_area = std::max(max_void_area, 4.5 * spacing * spacing);
                break;
            default:
                max_void_area = std::max(max_void_area, spacing * spacing);
                break;
        }
    };
    return max_void_area;
}

size_t Layer::get_extruder_id(unsigned int filament_id) const
{
    return m_object->print()->get_extruder_id(filament_id);
}

void
LayerRegion::remove_nonplanar_slices(SurfaceCollection topNonplanar) {
    Surfaces planar;
    Surfaces kept_nonplanar;
    for (const Surface &s : this->slices.surfaces)
        (s.is_nonplanar() ? kept_nonplanar : planar).push_back(s);

    this->slices.clear();
    ClipKey key;
    key.add(planar);
    key.add(topNonplanar.surfaces);
    this->slices.append(remembered_clip(key, [&] {
        return diff_ex(union_ex(planar), to_polygons(topNonplanar.surfaces), ApplySafetyOffset::No);
    }), stInternal);
    this->slices.append(std::move(kept_nonplanar));
}

void
LayerRegion::merge_nonplanar_shell_slices() {
    Surfaces out;
    Surfaces nonplanar;
    for (Surface &s : this->slices.surfaces)
        (s.is_nonplanar() ? nonplanar : out).emplace_back(std::move(s));
    std::stable_sort(nonplanar.begin(), nonplanar.end(), [](const Surface &l, const Surface &r) {
        if (l.source_surface_id != r.source_surface_id)
            return l.source_surface_id < r.source_surface_id;
        return l.distance_to_top < r.distance_to_top;
    });
    for (size_t i = 0; i < nonplanar.size();) {
        size_t j = i + 1;
        while (j < nonplanar.size() && nonplanar[j].same_nonplanar_shell(nonplanar[i]))
            ++ j;
        if (j == i + 1) {
            out.emplace_back(std::move(nonplanar[i]));
        } else {
            Polygons polygons;
            for (size_t k = i; k < j; ++ k)
                polygons_append(polygons, to_polygons(nonplanar[k].expolygon));
            Surface templ(nonplanar[i], ExPolygon());
            for (size_t k = i; k < j; ++ k)
                if (nonplanar[k].surface_type == stTopNonplanar)
                    templ.surface_type = stTopNonplanar;
            surfaces_append(out, union_safety_offset_ex(polygons), templ);
        }
        i = j;
    }
    this->slices.surfaces = std::move(out);
}

void
LayerRegion::clear_nonplanar_surfaces() {
    m_nonplanar_surfaces.clear();
}

void
LayerRegion::append_top_nonplanar_slices(SurfaceCollection topNonplanar) {
    this->slices.append(std::move(topNonplanar));
}

BoundingBox get_extents(const LayerRegion &layer_region)
{
    BoundingBox bbox;
    if (!layer_region.slices.surfaces.empty()) {
        bbox = get_extents(layer_region.slices.surfaces.front());
        for (auto it = layer_region.slices.surfaces.cbegin() + 1; it != layer_region.slices.surfaces.cend(); ++it)
            bbox.merge(get_extents(*it));
    }
    return bbox;
}

BoundingBox get_extents(const LayerRegionPtrs &layer_regions)
{
    BoundingBox bbox;
    if (!layer_regions.empty()) {
        bbox = get_extents(*layer_regions.front());
        for (auto it = layer_regions.begin() + 1; it != layer_regions.end(); ++it)
            bbox.merge(get_extents(**it));
    }
    return bbox;
}

}
