#include "BoundingBox.hpp"
#include "BrimEarsPoint.hpp"
#include "ClipperUtils.hpp"
#include "ClipperPrepared.hpp"
#include "EdgeGrid.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "I18N.hpp"
#include "Geometry.hpp"
#include "ExtrusionEntity.hpp"
#include "Layer.hpp"
#include "LiftingEdges.hpp"
#include "Point.hpp"
#include "ObjectID.hpp"
#include "Polygon.hpp"
#include "Line.hpp"
#include "MultiPoint.hpp"
#include "Polyline.hpp"
#include "Print.hpp"
#include "PrintBase.hpp"
#include "ShortestPath.hpp"
#include "libslic3r.h"
#include "DynamicPrintConfig.hpp"
#include "MaterialType.hpp"
#include "Model.hpp"
#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <tbb/parallel_for.h>

#include <boost/log/trivial.hpp>
#include <utility>
#include <vector>
#include "Config.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "MultiMaterialSegmentation.hpp"
#include "SurfaceCollection.hpp"
#include "TriangleMesh.hpp"

#ifndef NDEBUG
#endif

#if defined(BRIM_DEBUG_TO_SVG)
    #include "SVG.hpp"
#endif

namespace Slic3r {

static void append_and_translate(ExPolygons &dst, const ExPolygons &src, const PrintInstance &instance) {
    size_t dst_idx = dst.size();
    expolygons_append(dst, src);

    Point instance_shift = instance.shift_without_plate_offset();
    for (; dst_idx < dst.size(); ++dst_idx)
        dst[dst_idx].translate(instance_shift);
}
static void append_and_translate(const ExPolygons& src, const PrintInstance& instance,
    size_t instance_idx, std::map<ObjectInstanceID, ExPolygons>& brimAreaMap) {
    ExPolygons srcShifted = src;
    Point instance_shift = instance.shift_without_plate_offset();
    for (ExPolygon& expoly : srcShifted)
        expoly.translate(instance_shift);
    expolygons_append(brimAreaMap[{ instance.print_object->id(), instance_idx }], std::move(srcShifted));
}

static void append_and_translate(Polygons &dst, const Polygons &src, const PrintInstance &instance) {
    size_t dst_idx = dst.size();
    polygons_append(dst, src);
    Point instance_shift = instance.shift_without_plate_offset();
    for (; dst_idx < dst.size(); ++dst_idx)
        dst[dst_idx].translate(instance_shift);
}

static bool use_brim_efc_outline(const PrintObject &object)
{
    return (object.config().brim_use_efc_outline.value || object.config().brim_perforated.value)
        && object.config().elefant_foot_compensation.value > 0.
        && object.config().elefant_foot_compensation_layers.value > 0
        && object.config().raft_layers.value == 0;
}

static bool closest_point_on_expolygons(const ExPolygons &polygons, const Point &from, Point &closest_out)
{
    double min_dist2 = std::numeric_limits<double>::max();
    bool found = false;

    for (const ExPolygon &poly : polygons) {
        for (int i = 0; i < poly.num_contours(); ++i) {
            const Lines lines = poly.contour_or_hole(i).lines();
            for (const Line &line : lines) {
                Point candidate;
                const double dist2 = line.distance_to_squared(from, &candidate);
                if (dist2 < min_dist2) {
                    min_dist2 = dist2;
                    closest_out = candidate;
                    found = true;
                }
            }
        }
    }
    return found;
}

static int find_containing_expolygon_index(const ExPolygons &polygons, const Point &from)
{
    for (size_t idx = 0; idx < polygons.size(); ++idx) {
        if (polygons[idx].contains(from))
            return int(idx);
    }
    return -1;
}

static bool closest_point_on_matching_island(const ExPolygons &raw_outline, const ExPolygons &efc_outline, const Point &from, Point &closest_out)
{
    const int island_idx = find_containing_expolygon_index(raw_outline, from);
    if (island_idx >= 0) {
        ExPolygons island_outline = intersection_ex(efc_outline, raw_outline[island_idx]);
        if (!island_outline.empty())
            return closest_point_on_expolygons(island_outline, from, closest_out);
    }
    return closest_point_on_expolygons(efc_outline, from, closest_out);
}

static ExPolygons get_print_object_bottom_layer_expolygons(const PrintObject &print_object)
{
    ExPolygons ex_polygons;
    for (LayerRegion *region : print_object.layers().front()->regions())
        Slic3r::append(ex_polygons, closing_ex(region->slices.surfaces, float(SCALED_EPSILON)));
    if (print_object.config().brace_tall_parts.value) {
        const Polygons part = to_polygons(ex_polygons);
        for (const ExPolygon &island : print_object.layers().front()->lslices)
            if (intersection_ex(ExPolygons{ island }, part).empty())
                ex_polygons.emplace_back(island);
    }
    return ex_polygons;
}
double getadhesionCoeff(const PrintObject* printObject)
{
    auto& insts = printObject->instances();
    auto objectVolumes = insts[0].model_instance->get_object()->volumes;

    auto print = printObject->print();
    std::vector<size_t> extrudersFirstLayer;
    auto firstLayerRegions = printObject->layers().front()->regions();
    if (!firstLayerRegions.empty()) {
        for (const LayerRegion* regionPtr : firstLayerRegions) {
            if (regionPtr->has_extrusions())
                extrudersFirstLayer.push_back(regionPtr->region().extruder(frExternalPerimeter));
        }
    }
    double adhesionCoeff = 1;
    for (const ModelVolume* modelVolume : objectVolumes) {
        if (modelVolume->is_precise_seam()) continue;
        for (auto iter = extrudersFirstLayer.begin(); iter != extrudersFirstLayer.end(); iter++) {
            if (modelVolume->extruder_id() == *iter) {
                if (Model::extruderParamsMap.find(modelVolume->extruder_id()) != Model::extruderParamsMap.end()) {
                    std::string filament_type = Model::extruderParamsMap.at(modelVolume->extruder_id()).materialName;
                    double adhesion_coefficient = 1.0;
                    MaterialType::get_adhesion_coefficient(filament_type, adhesion_coefficient);
                    adhesionCoeff = adhesion_coefficient;
                }
            }
        }
    }

    return adhesionCoeff;
}

bool compSecondMoment(Polygon poly, Vec2d& sm)
{
    if (poly.is_clockwise())
        poly.make_counter_clockwise();

    sm = Vec2d(0., 0.);
    if (poly.points.size() >= 3) {
        Vec2d p1 = poly.points.back().cast<double>();
        for (const Point& p : poly.points) {
            Vec2d p2 = p.cast<double>();
            double a = cross2(p1, p2);

            sm += Vec2d((p1.y() * p1.y() + p1.y() * p2.y() + p2.y() * p2.y()), (p1.x() * p1.x() + p1.x() * p2.x() + p2.x() * p2.x())) * a / 12;
            p1 = p2;
        }
        return true;
    }
    return false;
}
struct ExPolyProp
{
    double aera = 0;
    Vec2d  centroid;
    Vec2d  secondMomentOfAreaRespectToCentroid;

};
bool compSecondMoment(const ExPolygon& expoly, ExPolyProp& expolyProp)
{
    double aera = expoly.contour.area();
    Vec2d cent = expoly.contour.centroid().cast<double>() * aera;
    Vec2d sm;
    if (!compSecondMoment(expoly.contour, sm))
        return false;

    for (auto& hole : expoly.holes) {
        double a = hole.area();
        aera += hole.area();
        cent += hole.centroid().cast<double>() * a;
        Vec2d smh;
        if (compSecondMoment(hole, smh))
            sm += -smh;
    }

    cent = cent / aera;
    sm = sm - Vec2d(cent.y() * cent.y(), cent.x() * cent.x()) * aera;
    expolyProp.aera = aera;
    expolyProp.centroid = cent;
    expolyProp.secondMomentOfAreaRespectToCentroid = sm;
    return true;
}

bool compSecondMoment(const ExPolygons& expolys, double& smExpolysX, double& smExpolysY)
{
    if (expolys.empty()) return false;
    std::vector<ExPolyProp> props;
    for (const ExPolygon& expoly : expolys) {
        ExPolyProp prop;
        if (compSecondMoment(expoly, prop))
            props.push_back(prop);
    }
    if (props.empty())
        return false;
    double totalArea = 0.;
    Vec2d staticMoment(0., 0.);
    for (const ExPolyProp& prop : props) {
        totalArea += prop.aera;
        staticMoment += prop.centroid * prop.aera;
    }
    double totalCentroidX = staticMoment.x() / totalArea;
    double totalCentroidY = staticMoment.y() / totalArea;

    smExpolysX = 0;
    smExpolysY = 0;
    for (const ExPolyProp& prop : props) {
        double deltaX = prop.centroid.x() - totalCentroidX;
        double deltaY = prop.centroid.y() - totalCentroidY;
        smExpolysX += prop.secondMomentOfAreaRespectToCentroid.x() + prop.aera * deltaY * deltaY;
        smExpolysY += prop.secondMomentOfAreaRespectToCentroid.y() + prop.aera * deltaX * deltaX;
    }

    return true;
}
double configBrimWidthByVolumeGroups(double adhesion, double maxSpeed, const std::vector<ModelVolume*> modelVolumePtrs, const ExPolygons& expolys, double &groupHeight, bool shrinking = true)
{
    double height = 0;
    BoundingBoxf3 mergedBbx;
    for (const auto& modelVolumePtr : modelVolumePtrs) {
        if (modelVolumePtr->is_model_part()) {
            Slic3r::Transform3d t;
            if (modelVolumePtr->get_object()->instances.size() > 0)
                t = modelVolumePtr->get_object()->instances.front()->get_matrix() * modelVolumePtr->get_matrix();
            else
                t = modelVolumePtr->get_matrix();
            auto bbox = modelVolumePtr->mesh().transformed_bounding_box(t);
            mergedBbx.merge(bbox);
        }
    }
    auto bbox_size = mergedBbx.size();
    height = bbox_size(2);
    groupHeight = height;
    double Ixx = -1.e30, Iyy = -1.e30;
    if (!expolys.empty()) {
        if (!compSecondMoment(expolys, Ixx, Iyy))
            Ixx = Iyy = -1.e30;
    }
    Ixx = Ixx * SCALING_FACTOR * SCALING_FACTOR * SCALING_FACTOR * SCALING_FACTOR;
    Iyy = Iyy * SCALING_FACTOR * SCALING_FACTOR * SCALING_FACTOR * SCALING_FACTOR;

    BoundingBox bbox2;
    for (const auto& expoly : expolys)
        bbox2.merge(get_extents(expoly.contour));
    const double& bboxX = bbox2.size()(0);
    const double& bboxY = bbox2.size()(1);
    double thermalLength = sqrt(bboxX * bboxX + bboxY * bboxY) * SCALING_FACTOR;
    double thermalLengthRef = Model::getThermalLength(modelVolumePtrs);

    double height_to_area = std::max(height / Ixx * (bbox2.size()(1) * SCALING_FACTOR), height / Iyy * (bbox2.size()(0) * SCALING_FACTOR)) * height / 1920;
    double brim_width = adhesion * std::min(std::min(std::max(height_to_area * maxSpeed, shrinking ? thermalLength * 8. / thermalLengthRef * std::min(height, 30.) / 30. : 0.), 18.), 1.5 * thermalLength);
    if (brim_width < 5 && brim_width < 1.5 * thermalLength)
        brim_width = 0;
    if (brim_width > 18) brim_width = 18.;

    return brim_width;
}

static ExPolygons make_brim_ears_auto(const ExPolygons& obj_expoly, coord_t size_ear, coord_t ear_detection_length,
                                      coordf_t brim_ears_max_angle, bool is_outer_brim) {
    ExPolygons mouse_ears_ex;
    if (size_ear <= 0) {
        return mouse_ears_ex;
    }
    const coordf_t angle_threshold = (180 - brim_ears_max_angle) * PI / 180.0;
    Points pt_ears;
    for (const ExPolygon &poly : obj_expoly) {
        Polygon decimated_polygon = poly.contour;
        if (ear_detection_length > 0) {
            Points points = poly.contour.points;
            points.push_back(points.front());
            points = MultiPoint::_douglas_peucker(points, ear_detection_length);
            if (points.size() > 4) {
                points.erase(points.end() - 1);
                decimated_polygon.points = points;
            }
        }

        append(pt_ears, is_outer_brim ? decimated_polygon.convex_points(angle_threshold)
                                      : decimated_polygon.concave_points(angle_threshold));
    }

    Polygon point_round;
    for (size_t i = 0; i < POLY_SIDE_COUNT; i++) {
        double angle = (2.0 * PI * i) / POLY_SIDE_COUNT;
        point_round.points.emplace_back(size_ear * cos(angle), size_ear * sin(angle));
    }

    for (Point &pt : pt_ears) {
        mouse_ears_ex.emplace_back();
        mouse_ears_ex.back().contour = point_round;
        mouse_ears_ex.back().contour.translate(pt);
    }

    return mouse_ears_ex;
}

static ExPolygons brim_along(const Points &points, const Polygon &contour, double width)
{
    const Polygons near_contour = offset(contour, float(scale_(1.)));
    Polygon        disc;
    for (int i = 0; i < 48; ++i)
        disc.points.emplace_back(width * std::cos(i * PI / 24.), width * std::sin(i * PI / 24.));
    Polygons discs;
    for (const Point &point : points)
        if (contains(near_contour, point)) {
            discs.emplace_back(disc);
            discs.back().translate(point);
        }
    return union_ex(discs);
}

static ExPolygons make_brim_ears(const PrintObject* object)
{
    ExPolygons mouse_ears_ex;
    BrimPoints brim_ear_points = object->model_object()->brim_points;
    if (brim_ear_points.size() <= 0) {
        return mouse_ears_ex;
    }
    const bool use_efc_outline = use_brim_efc_outline(*object);
    const ExPolygons &raw_outline = object->layers().front()->lslices;
    ExPolygons efc_outline_storage;
    const ExPolygons* efc_outline = nullptr;

    const Geometry::Transformation& trsf = object->model_object()->instances[0]->get_transformation();
    Transform3d model_trsf = trsf.get_matrix_no_offset();
    const Point &center_offset = object->center_offset();
    model_trsf = model_trsf.pretranslate(Vec3d(- unscale<double>(center_offset.x()), - unscale<double>(center_offset.y()), 0));
    for (auto &pt : brim_ear_points) {
        Vec3f world_pos = pt.transform(trsf.get_matrix());
        if ( world_pos.z() > 0) continue;
        Polygon point_round;
        const coord_t size_ear = scale_(pt.head_front_radius);
        for (size_t i = 0; i < POLY_SIDE_COUNT; i++) {
            double angle = (2.0 * PI * i) / POLY_SIDE_COUNT;
            point_round.points.emplace_back(size_ear * cos(angle), size_ear * sin(angle));
        }
        mouse_ears_ex.emplace_back();
        mouse_ears_ex.back().contour = point_round;
        Vec3f pos = pt.transform(model_trsf);
        int32_t pt_x = scale_(pos.x());
        int32_t pt_y = scale_(pos.y());

        if (use_efc_outline) {
            if (efc_outline == nullptr) {
                efc_outline_storage = get_print_object_bottom_layer_expolygons(*object);
                efc_outline = &efc_outline_storage;
            }

            if (!efc_outline->empty()) {
                Point closest_point;
                if (closest_point_on_matching_island(
                        raw_outline,
                        *efc_outline,
                        Point(pt_x, pt_y),
                        closest_point)) {
                    pt_x = closest_point.x();
                    pt_y = closest_point.y();
                }
            }
        }

        mouse_ears_ex.back().contour.translate(Point(pt_x, pt_y));
    }
    return mouse_ears_ex;
}

static ExPolygons brim_tabs(const Polygons &outlines, const ExPolygons &part)
{
    struct Corner { double at; bool outward; };
    const double  pitch      = scale_(8.);
    const double  sharp      = Geometry::deg2rad(45.);
    const double  pointed    = Geometry::deg2rad(100.);
    const Polygon tab        = make_circle(scale_(0.75), scale_(0.01));
    const Polygon point_tab  = make_circle(scale_(1.25), scale_(0.01));
    Polygons      tabs;
    for (Polygon outline : outlines) {
        outline.make_counter_clockwise();
        outline.douglas_peucker(scale_(0.05));
        const Points &pts    = outline.points;
        const double  length = outline.length();
        if (pts.size() < 3)
            continue;
        std::vector<Corner> corners;
        std::vector<double> walked{ 0. };
        for (size_t i = 0; i < pts.size(); ++i) {
            const Vec2d  in   = (pts[i] - pts[i == 0 ? pts.size() - 1 : i - 1]).cast<double>();
            const Vec2d  out  = (pts[i + 1 == pts.size() ? 0 : i + 1] - pts[i]).cast<double>();
            const double turn = std::atan2(cross2(in, out), in.dot(out));
            const double at   = walked.back();
            if (std::abs(turn) > sharp && (corners.empty() || (at - corners.back().at > 0.5 * pitch && corners.front().at + length - at > 0.5 * pitch))) {
                corners.push_back({ at, turn > 0. });
                if (turn > 0.) {
                    tabs.emplace_back(turn > pointed ? point_tab : tab);
                    tabs.back().translate(pts[i]);
                }
            }
            walked.emplace_back(at + out.norm());
        }
        auto add_side_tab = [&](double at) {
            at             = std::fmod(at, length);
            const size_t i = std::min(size_t(std::upper_bound(walked.begin(), walked.end(), at) - walked.begin()), pts.size()) - 1;
            const Vec2d  a = pts[i].cast<double>(), b = pts[i + 1 == pts.size() ? 0 : i + 1].cast<double>();
            tabs.emplace_back(tab);
            tabs.back().translate(Point((a + (b - a).normalized() * (at - walked[i])).cast<coord_t>()));
        };
        if (corners.empty()) {
            const int count = std::max(3, int(std::lround(length / pitch)));
            for (int k = 0; k < count; ++k)
                add_side_tab(length * k / count);
        }
        for (size_t i = 0; i < corners.size(); ++i) {
            const Corner &from  = corners[i];
            const Corner  to    = i + 1 < corners.size() ? corners[i + 1] : Corner{ corners.front().at + length, corners.front().outward };
            const double  first = from.outward ? 1. : 0.5, last = to.outward ? 1. : 0.5;
            const int     count = int(std::lround((to.at - from.at) / pitch - first - last + 1.));
            for (int k = 0; k < count; ++k)
                add_side_tab(from.at + (to.at - from.at) * (first + k) / (first + last + count - 1.));
        }
    }
    return diff_ex(tabs, part);
}

static ExPolygons outer_inner_brim_area(Print& print,
    const float no_brim_offset, std::map<ObjectInstanceID, ExPolygons>& brimAreaMap,
    std::vector<std::pair<ObjectID, unsigned int>>& objPrintVec,
    std::vector<unsigned int>& printExtruders)
{
    unsigned int support_material_extruder = printExtruders.front() + 1;
    Flow flow = print.brim_flow();

    ExPolygons brim_area;
    ExPolygons no_brim_area;
    Polygons   holes;

    struct brimWritten {
        bool obj;
        bool sup;
    };
    std::map<ObjectID, brimWritten> brimToWrite;
    for (const auto& objectWithExtruder : objPrintVec)
        brimToWrite.insert({ objectWithExtruder.first, {true,true} });

    ExPolygons objectIslands;
    for (unsigned int extruderNo : printExtruders) {
        ++extruderNo;
        for (const auto& objectWithExtruder : objPrintVec) {
            const PrintObject* object = print.get_object(objectWithExtruder.first);
            const BrimType     brim_type = object->config().brim_type.value;
            const bool         perforated = object->config().brim_perforated.value;
            const double       overlap = use_brim_efc_outline(*object) ? object->config().elefant_foot_compensation.value : 0.;
            float              brim_offset = scale_(perforated ? std::clamp(overlap + 0.1, 0.25, 0.5) : object->config().brim_object_gap.value);
            double             flowWidth = print.brim_flow().scaled_spacing() * SCALING_FACTOR;
            float              brim_width = scale_(floor(object->config().brim_width.value / flowWidth / 2) * flowWidth * 2);
            const float        scaled_flow_width = print.brim_flow().scaled_spacing();
            const float        scaled_additional_brim_width = scale_(floor(5 / flowWidth / 2) * flowWidth * 2);
            const float        scaled_half_min_adh_length = scale_(1.1);
            const bool         lifting_only = brim_type == btLiftingEdges;
            bool               has_brim_auto = brim_type == btAutoBrim || lifting_only;
            const bool         use_auto_brim_ears = object->config().brim_type == btEar;
            const bool         use_brim_ears = object->config().brim_type == btPainted;
            const bool         use_inner_brim_ears = (use_auto_brim_ears || use_brim_ears) && !object->config().brim_ears_outer_only.value;
            const bool         has_inner_brim = brim_type == btInnerOnly || brim_type == btOuterAndInner || use_inner_brim_ears;
            const bool         has_outer_brim = brim_type == btOuterOnly || brim_type == btOuterAndInner || has_brim_auto || brim_type == btLeadingEdgeOnly || use_auto_brim_ears || use_brim_ears;
            coord_t            ear_detection_length = scale_(object->config().brim_ears_detection_length.value);
            coordf_t           brim_ears_max_angle = object->config().brim_ears_max_angle.value;
            const bool         use_efc_outline = use_brim_efc_outline(*object);
            ExPolygons         brim_slices_storage;
            const ExPolygons*  brim_slices = nullptr;
            if (use_efc_outline)
                brim_slices_storage = get_print_object_bottom_layer_expolygons(*object);
            brim_slices = use_efc_outline ? &brim_slices_storage : &object->layers().front()->lslices;

            ExPolygons         outer_tabs, inner_tabs;
            if (perforated) {
                Polygons contours, openings;
                for (const ExPolygon &island : *brim_slices) {
                    contours.emplace_back(island.contour);
                    append(openings, island.holes);
                }
                if (has_outer_brim)
                    outer_tabs = brim_tabs(contours, *brim_slices);
                if (has_inner_brim)
                    inner_tabs = brim_tabs(openings, *brim_slices);
            }
            ExPolygons         brim_area_object;
            ExPolygons         no_brim_area_object;
            ExPolygons         no_brim_area_support;
            Polygons           holes_object;
            Polygons           holes_support;
            if (objectWithExtruder.second == extruderNo && brimToWrite.at(object->id()).obj) {
                double             adhesion = getadhesionCoeff(object);
                double             maxSpeed = Model::findMaxSpeed(object->model_object());
                Points             lifting;
                if (lifting_only) {
                    const ModelVolumePtrs &volumes = object->model_object()->volumes;
                    double                 height  = 0.;
                    const bool             shrinks = configBrimWidthByVolumeGroups(adhesion, maxSpeed, volumes, object->layers().front()->lslices, height) > 0.;
                    lifting = lifting_edges(*object, 800. / Model::getThermalLength(volumes), 3. / adhesion, shrinks);
                }
                for (const auto& volumeGroup : object->firstLayerObjGroups()) {
                    std::vector<ModelVolume*> groupVolumePtrs;
                    for (auto& volumeID : volumeGroup.volume_ids) {
                        ModelVolume* currentModelVolumePtr = nullptr;
                        const PrintObject* shared_object = object->get_shared_object();
                        if (!shared_object)
                            shared_object = object;
                        for (auto volumePtr : shared_object->model_object()->volumes) {
                            if (volumePtr->id() == volumeID) {
                                currentModelVolumePtr = volumePtr;
                                break;
                            }
                        }
                        if (currentModelVolumePtr != nullptr) groupVolumePtrs.push_back(currentModelVolumePtr);
                    }
                    if (groupVolumePtrs.empty()) continue;
                    double groupHeight = 0.;
                    double lifting_width = 0.;
                    if (has_brim_auto) {
                        double brimWidthRaw = configBrimWidthByVolumeGroups(adhesion, maxSpeed, groupVolumePtrs, volumeGroup.slices, groupHeight);
                        if (lifting_only) {
                            lifting_width = std::max(5., brimWidthRaw);
                            brimWidthRaw = configBrimWidthByVolumeGroups(adhesion, maxSpeed, groupVolumePtrs, volumeGroup.slices, groupHeight, false);
                        }
                        if (print.config().print_sequence.value == PrintSequence::ByObject && print.num_object_instances() > 1) {
                            brimWidthRaw  = std::min(brimWidthRaw, object->config().brim_width.value);
                            lifting_width = std::min(lifting_width, object->config().brim_width.value);
                        }
                        brim_width = scale_(floor(brimWidthRaw / flowWidth / 2) * flowWidth * 2);
                    }
                    ExPolygons volume_group_slices_efc;
                    const ExPolygons* volume_group_slices = &volumeGroup.slices;
                    if (use_efc_outline) {
                        volume_group_slices_efc = intersection_ex(*brim_slices, volumeGroup.slices);
                        volume_group_slices = &volume_group_slices_efc;
                    }
                    for (const ExPolygon& ex_poly : *volume_group_slices) {
                            float brim_width_mod;
                            if (brim_width < scale_(5.) && has_brim_auto && groupHeight > 10.) {
                                brim_width_mod = ex_poly.area() / ex_poly.contour.length() < scaled_half_min_adh_length
                                    && brim_width < scaled_flow_width ? brim_width + scaled_additional_brim_width : brim_width;
                            }
                            else {
                                brim_width_mod = brim_width;
                            }
                            if (has_brim_auto) {
                                BoundingBox bbox2 = ex_poly.contour.bounding_box();
                                brim_width_mod = std::min(brim_width_mod, float(std::max(bbox2.size()(0), bbox2.size()(1))));
                            }
                            brim_width_mod = floor(brim_width_mod / scaled_flow_width / 2) * scaled_flow_width * 2;

                            Polygons ex_poly_holes_reversed = ex_poly.holes;
                            polygons_reverse(ex_poly_holes_reversed);

                            if (has_outer_brim) {
                                auto innerExpoly = offset_ex(ex_poly.contour, brim_offset, jtRound, SCALED_RESOLUTION);
                                ExPolygons outerExpoly;
                                if (use_brim_ears) {
                                    outerExpoly = make_brim_ears(object);
                                } else if (use_auto_brim_ears) {
                                    coord_t size_ear = (brim_width_mod - brim_offset - flow.scaled_spacing());
                                    outerExpoly = make_brim_ears_auto(innerExpoly, size_ear, ear_detection_length, brim_ears_max_angle, true);
                                } else if (lifting_only && brim_width_mod <= 0.f) {
                                    outerExpoly = brim_along(lifting, ex_poly.contour, brim_offset + scale_(floor(lifting_width / flowWidth / 2) * flowWidth * 2));
                                }else {
                                    outerExpoly = offset_ex(innerExpoly, brim_width_mod, jtRound, SCALED_RESOLUTION);
                                }
                                append(brim_area_object, diff_ex(outerExpoly, outer_tabs.empty() ? innerExpoly : diff_ex(innerExpoly, outer_tabs)));
                            }
                            if (has_inner_brim) {
                                ExPolygons outerExpoly;
                                auto innerExpoly = offset_ex(ex_poly_holes_reversed, -brim_width - brim_offset);
                                if (use_brim_ears) {
                                    outerExpoly = make_brim_ears(object);
                                } else if (use_auto_brim_ears) {
                                    coord_t size_ear = (brim_width - brim_offset - flow.scaled_spacing());
                                    outerExpoly = make_brim_ears_auto(offset_ex(ex_poly_holes_reversed, -brim_offset), size_ear, ear_detection_length, brim_ears_max_angle, false);
                                }else {
                                    outerExpoly = offset_ex(ex_poly_holes_reversed, -brim_offset);
                                }
                                if (!inner_tabs.empty())
                                    outerExpoly = union_ex(outerExpoly, inner_tabs);
                                append(brim_area_object, intersection_ex(diff_ex(outerExpoly, innerExpoly), ex_poly_holes_reversed));
                            }
                            if (!has_inner_brim) {
                                append(no_brim_area_object, diff_ex(ex_poly_holes_reversed, offset_ex(ex_poly_holes_reversed, -no_brim_offset)));
                            }
                            if (!has_outer_brim)
                                append(no_brim_area_object, diff_ex(offset(ex_poly.contour, no_brim_offset), ex_poly_holes_reversed));
                            append(holes_object, ex_poly_holes_reversed);
                        }
                    }
                auto objectIsland = offset_ex(*brim_slices, brim_offset, jtRound, SCALED_RESOLUTION);
                for (const ExPolygons *tabs : { &outer_tabs, &inner_tabs })
                    if (!tabs->empty())
                        objectIsland = diff_ex(objectIsland, *tabs);
                append(no_brim_area_object, objectIsland);

                brimToWrite.at(object->id()).obj = false;
                for (size_t instance_idx = 0; instance_idx < object->instances().size(); ++instance_idx) {
                    const PrintInstance& instance = object->instances()[instance_idx];
                    if (!brim_area_object.empty())
                        append_and_translate(brim_area_object, instance, instance_idx, brimAreaMap);
                    append_and_translate(no_brim_area, no_brim_area_object, instance);
                    append_and_translate(holes, holes_object, instance);
                    append_and_translate(objectIslands, objectIsland, instance);

                }
                for (const auto& [key, areas] : brimAreaMap)
                    if (key.object_id == object->id())
                        expolygons_append(brim_area, areas);
            }
            support_material_extruder = object->config().support_filament;
            if (support_material_extruder == 0 && object->has_support_material()) {
                if (print.config().print_sequence == PrintSequence::ByObject)
                    support_material_extruder = objectWithExtruder.second;
                else
                    support_material_extruder = printExtruders.front() + 1;
            }
            if (support_material_extruder == extruderNo && brimToWrite.at(object->id()).sup) {
                if (!object->support_layers().empty() && object->support_layers().front()->support_type==stInnerNormal) {
                    for (const Polygon& support_contour : object->support_layers().front()->fills_before_simplifying().polygons_covered_by_spacing()) {
                        no_brim_area_support.emplace_back(support_contour);
                    }
                }
                if (!object->support_layers().empty() && object->support_layers().front()->support_type == stInnerTree) {
                    for (const ExPolygon &ex_poly : object->support_layers().front()->lslices) {
                        if (!has_outer_brim)
                            append(no_brim_area_support, diff_ex(offset(ex_poly.contour, no_brim_offset), ex_poly.holes));
                        if (!has_inner_brim && !has_outer_brim)
                            append(no_brim_area_support, offset_ex(ex_poly.holes, -no_brim_offset));
                        append(holes_support, ex_poly.holes);
                        if (has_inner_brim || has_outer_brim)
                            append(no_brim_area_support, offset_ex(ex_poly.contour, 0));
                        no_brim_area_support.emplace_back(ex_poly.contour);
                    }
                }
                brimToWrite.at(object->id()).sup = false;
                for (const PrintInstance& instance : object->instances()) {
                    append_and_translate(no_brim_area, no_brim_area_support, instance);
                    append_and_translate(holes, holes_support, instance);
                }
            }
        }
    }

    int  extruder_nums = print.config().nozzle_diameter.values.size();
    const Polygon bed = Model::getBedPolygon();
    std::vector<Polygons> extruder_unprintable_area = print.get_extruder_printable_polygons();
    if (extruder_unprintable_area.empty()) {
        extruder_unprintable_area.resize(extruder_nums, Polygons{bed});
    }
    std::vector<int> filament_map = print.get_filament_maps();

    if (print.has_wipe_tower() && !print.get_fake_wipe_tower().outer_wall.empty()) {
        ExPolygons expolyFromLines{};
        for (auto polyline : print.get_fake_wipe_tower().outer_wall.begin()->second) {
            polyline.remove_duplicate_points();
            expolyFromLines.emplace_back(polyline.points);
            expolyFromLines.back().translate(Point(scale_(print.get_fake_wipe_tower().pos[0]), scale_(print.get_fake_wipe_tower().pos[1])));
        }
        expolygons_append(no_brim_area, expolyFromLines);
    }

    for (const PrintObject* object : print.objects()) {
        ExPolygons extruder_no_brim_area = no_brim_area;
        auto iter = std::find_if(objPrintVec.begin(), objPrintVec.end(), [object](const std::pair<ObjectID, unsigned int>& item) {
            return item.first == object->id();
        });

        if (iter != objPrintVec.end()) {
            int extruder_id = filament_map[iter->second - 1] - 1;
            auto bedPoly = extruder_unprintable_area[extruder_id];
            auto bedExPoly   = diff_ex((offset(bedPoly, scale_(30.), jtRound, SCALED_RESOLUTION)), {bedPoly});
            if (!bedExPoly.empty()) {
                extruder_no_brim_area.push_back(bedExPoly.front());
            }

        }

        bool clipped = false;
        for (auto& [key, areas] : brimAreaMap) {
            if (key.object_id != object->id())
                continue;
            const bool outside = !bed.empty() && !diff_ex(areas, Polygons{bed}).empty();
            clipped = clipped || outside;
            areas = diff_ex(areas, extruder_no_brim_area);
            if (outside)
                areas = intersection_ex(areas, Polygons{bed});
        }
        if (clipped)
            print.active_step_add_warning(PrintStateBase::WarningLevel::NON_CRITICAL, WarningCode{ "brim_clipped" },
                I18N::translate(L("Part of the brim was clipped at the bed edge. Move the objects inward for a full brim.")));

    }

    brim_area.clear();
    const PreparedClip object_islands(objectIslands);
    for (const PrintObject* object : print.objects()) {
        for (auto map_it = brimAreaMap.begin(); map_it != brimAreaMap.end(); ++map_it) {
            if (map_it->first.object_id != object->id())
                continue;

            ExPolygons otherExPolys;
            for (const auto& [other_key, other_areas] : brimAreaMap)
                if (other_key != map_it->first)
                    expolygons_append(otherExPolys, other_areas);

            auto tempArea = map_it->second;
            map_it->second.clear();

            const PreparedClip other_brims(otherExPolys);
            std::vector<BoundingBox> boxes;
            boxes.reserve(tempArea.size());
            for (const ExPolygon &area : tempArea)
                boxes.emplace_back(get_extents(area));
            std::vector<char>  touches(tempArea.size(), 0);
            tbb::parallel_for(size_t(0), tempArea.size(), [&](size_t ia) {
                const ExPolygons offsetedTa = offset_ex(tempArea[ia], print.brim_flow().scaled_spacing() * 2, jtRound, SCALED_RESOLUTION);
                if (!intersection_ex(offsetedTa, object_islands).empty() || !intersection_ex(offsetedTa, other_brims).empty()) {
                    touches[ia] = 1;
                    return;
                }
                const auto meets_nearby = [&](float slack) {
                    const ExPolygons  reach     = offset_ex(tempArea[ia], print.brim_flow().scaled_spacing() * 2 + slack, jtRound, SCALED_RESOLUTION);
                    const BoundingBox reach_box = get_extents(reach);
                    ExPolygons        nearby;
                    for (size_t iao = 0; iao != tempArea.size(); ++iao)
                        if (iao != ia && boxes[iao].overlap(reach_box))
                            nearby.push_back(tempArea[iao]);
                    return !nearby.empty() && !intersection_ex(reach, nearby).empty();
                };
                if (meets_nearby(-2 * SCALED_RESOLUTION)) {
                    touches[ia] = 1;
                    return;
                }
                if (!meets_nearby(2 * SCALED_RESOLUTION))
                    return;
                ExPolygons otherExPoly;
                otherExPoly.reserve(tempArea.size() - 1);
                for (size_t iao = 0; iao != tempArea.size(); ++iao)
                    if (iao != ia) otherExPoly.push_back(tempArea[iao]);
                touches[ia] = !intersection_ex(offsetedTa, otherExPoly).empty();
            });
            for (size_t ia = 0; ia != tempArea.size(); ++ia)
                if (touches[ia])
                    map_it->second.push_back(std::move(tempArea[ia]));
            expolygons_append(brim_area, map_it->second);
        }
    }
    return brim_area;
}
static void optimize_polylines_by_reversing(Polylines *polylines)
{
    for (size_t poly_idx = 1; poly_idx < polylines->size(); ++poly_idx) {
        const Polyline &prev = (*polylines)[poly_idx - 1];
        Polyline &      next = (*polylines)[poly_idx];

        if (!next.is_closed()) {
            double dist_to_start = (next.first_point() - prev.last_point()).cast<double>().norm();
            double dist_to_end   = (next.last_point() - prev.last_point()).cast<double>().norm();

            if (dist_to_end < dist_to_start)
                next.reverse();
        }
    }
}

static Polylines connect_brim_lines(Polylines &&polylines, const Polygons &brim_area, float max_connection_length)
{
    if (polylines.empty())
        return {};

    BoundingBox bbox = get_extents(polylines);
    bbox.merge(get_extents(brim_area));

    EdgeGrid::Grid grid(bbox.inflated(SCALED_EPSILON));
    grid.create(brim_area, polylines, coord_t(scale_(10.)));

    struct Visitor
    {
        explicit Visitor(const EdgeGrid::Grid &grid) : grid(grid) {}

        bool operator()(coord_t iy, coord_t ix)
        {
            auto cell_data_range = grid.cell_data_range(iy, ix);
            this->intersect      = false;
            for (auto it_contour_and_segment = cell_data_range.first; it_contour_and_segment != cell_data_range.second; ++it_contour_and_segment) {
                auto segment = grid.segment(*it_contour_and_segment);
                if (Geometry::segments_intersect(segment.first, segment.second, brim_line.a, brim_line.b)) {
                    this->intersect = true;
                    return false;
                }
            }
            return true;
        }

        const EdgeGrid::Grid &grid;
        Line                  brim_line;
        bool                  intersect = false;

    } visitor(grid);

    {
        size_t poly_idx = 0;
        for (; poly_idx < polylines.size() && polylines[poly_idx].empty(); ++ poly_idx) ;
        size_t end = ++ poly_idx;
        double max_connection_length2 = Slic3r::sqr(max_connection_length);
        for (; poly_idx < polylines.size(); ++poly_idx) {
            Polyline &next = polylines[poly_idx];
            if (! next.empty()) {
                Polyline &prev = polylines[end - 1];
                bool   connect = false;
                if (! prev.is_closed() && ! next.is_closed()) {
                    double dist2 = (prev.last_point() - next.first_point()).cast<double>().squaredNorm();
                    if (dist2 <= max_connection_length2) {
                        visitor.brim_line.a = prev.last_point();
                        visitor.brim_line.b = next.first_point();
                        visitor.brim_line.extend(-SCALED_EPSILON);
                        grid.visit_cells_intersecting_line(visitor.brim_line.a, visitor.brim_line.b, visitor);
                        connect = ! visitor.intersect;
                    }
                }
                if (connect) {
                    append(prev.points, std::move(next.points));
                } else {
                    if (end < poly_idx)
                        polylines[end] = std::move(next);
                    ++ end;
                }
            }
        }
        if (end < polylines.size())
            polylines.erase(polylines.begin() + int(end), polylines.end());
    }

    return std::move(polylines);
}
Polygons tryExPolygonOffset(const ExPolygons& islandAreaEx, const Print& print)
{
    const auto scaled_resolution = scaled<double>(print.config().resolution.value);
    Polygons   loops;
    ExPolygons islands_ex;
    Flow       flow = print.brim_flow();

    double resolution = 0.0125 / SCALING_FACTOR;
    islands_ex = islandAreaEx;
    for (ExPolygon& poly_ex : islands_ex)
        poly_ex.douglas_peucker(resolution);
    islands_ex = offset_ex(std::move(islands_ex), -0.5f * float(flow.scaled_spacing()), jtRound, resolution);
    for (size_t i = 0; !islands_ex.empty(); ++i) {
        for (ExPolygon& poly_ex : islands_ex)
            poly_ex.douglas_peucker(resolution);
        polygons_append(loops, to_polygons(islands_ex));
        islands_ex = offset_ex(std::move(islands_ex), -1.3f*float(flow.scaled_spacing()), jtRound, resolution);
        for (ExPolygon& poly_ex : islands_ex)
            poly_ex.douglas_peucker(resolution);
        islands_ex = offset_ex(std::move(islands_ex), 0.3f*float(flow.scaled_spacing()), jtRound, resolution);
    }
    return loops;
}
static ExtrusionEntityCollection makeBrimInfillImpl(const ExPolygons& singleBrimArea, const Print& print, const Polygons& islands_area, bool apply_plate_offset) {
    Polygons        loops = tryExPolygonOffset(singleBrimArea, print);
    Flow  flow = print.brim_flow();
    loops = union_pt_chained_outside_in(loops);

    std::vector<Polylines> loops_pl_by_levels;
    {
        Polylines              loops_pl = to_polylines(loops);
        loops_pl_by_levels.assign(loops_pl.size(), Polylines());
        tbb::parallel_for(tbb::blocked_range<size_t>(0, loops_pl.size()),
            [&loops_pl_by_levels, &loops_pl ](const tbb::blocked_range<size_t>& range) {
                for (size_t i = range.begin(); i < range.end(); ++i) {
                    loops_pl_by_levels[i] = chain_polylines({ std::move(loops_pl[i]) });
                }
            });
    }

    ExtrusionEntityCollection brim;
    Polylines all_loops;
    for (Polylines& polylines : loops_pl_by_levels)
        append(all_loops, std::move(polylines));
    loops_pl_by_levels.clear();

    optimize_polylines_by_reversing(&all_loops);
    all_loops = connect_brim_lines(std::move(all_loops), offset(singleBrimArea, float(SCALED_EPSILON)), float(flow.scaled_spacing()) * 2.f);

    if (apply_plate_offset) {
        auto plate_offset = print.get_plate_origin();
        Point scaled_plate_offset = Point(scaled(plate_offset.x()), scaled(plate_offset.y()));
        for (Polyline& one_loop : all_loops)
            one_loop.translate(scaled_plate_offset);
    }

    extrusion_entities_append_loops_and_paths(brim.entities, std::move(all_loops), erBrim, float(flow.mm3_per_mm()), float(flow.width()), float(print.skirt_first_layer_height()));
    return brim;
}

ExtrusionEntityCollection makeBrimInfill(const ExPolygons& singleBrimArea, const Print& print, const Polygons& islands_area)
{
    return makeBrimInfillImpl(singleBrimArea, print, islands_area, true);
}

ExtrusionEntityCollection makeBrimInfillFromPlateCoordinates(const ExPolygons& singleBrimArea, const Print& print, const Polygons& islands_area)
{
    return makeBrimInfillImpl(singleBrimArea, print, islands_area, false);
}

void make_brim(Print& print, PrintTryCancel try_cancel, Polygons& islands_area,
    std::map<ObjectID, ExtrusionEntityCollection>& brimMap,
    std::map<ObjectInstanceID, ExtrusionEntityCollection>& brimMapByInstance,
    std::vector<std::pair<ObjectID, unsigned int>> &objPrintVec,
    std::vector<unsigned int>& printExtruders,
    std::map<ObjectInstanceID, ExPolygons>* objectBrimAreasByInstanceOut)
{
    if (print.config().belt_printer.value)
        return;

    Model::setExtruderParams(print.full_print_config(), int(print.config().filament_type.size()));

    std::map<ObjectInstanceID, ExPolygons> brimAreaMap;
    Flow                 flow = print.brim_flow();
    ExPolygons           islands_area_ex = outer_inner_brim_area(print,
        float(flow.scaled_spacing()), brimAreaMap, objPrintVec, printExtruders);

    if (!print.config().combine_brims) {
        ExPolygons claimed_area;
        for (auto& [_, areas] : brimAreaMap) {
            areas = diff_ex(areas, claimed_area);
            expolygons_append(claimed_area, areas);
        }
    }

    for (const ObjectID printObjID : print.print_object_ids()) {
        BoundingBox bbx;
        PrintObject* object = const_cast<PrintObject*>(print.get_object(printObjID));
        const ExPolygons brim_slices = use_brim_efc_outline(*object) ?
            get_print_object_bottom_layer_expolygons(*object) : object->layers().front()->lslices;
        for (const ExPolygon& ex_poly : brim_slices)
            for (const PrintInstance& instance : object->instances()) {
                auto ex_poly_translated = ex_poly;
                ex_poly_translated.translate(instance.shift_without_plate_offset());
                bbx.merge(get_extents(ex_poly_translated.contour));
            }
        if (!object->support_layers().empty())
        for (const Polygon& support_contour : object->support_layers().front()->fills_before_simplifying().polygons_covered_by_spacing())
            for (const PrintInstance& instance : object->instances()) {
                auto ex_poly_translated = support_contour;
                ex_poly_translated.translate(instance.shift_without_plate_offset());
                bbx.merge(get_extents(ex_poly_translated));
            }
        for (const auto& [key, areas] : brimAreaMap)
            if (key.object_id == printObjID)
                for (const ExPolygon& ex_poly : areas)
                    bbx.merge(get_extents(ex_poly.contour));
        object->firstLayerObjectBrimBoundingBox = bbx;
    }

    islands_area = to_polygons(islands_area_ex);

    const Vec3d plate_offset = print.get_plate_origin();
    Point plate_shift = Point(scaled(plate_offset.x()), scaled(plate_offset.y()));
    for (size_t iia = 0; iia < islands_area.size(); ++iia)
        islands_area[iia].translate(plate_shift);

    auto translate_area_map = [plate_shift](const auto& src) {
        auto dst = src;
        for (auto& [_, areas] : dst)
            for (ExPolygon& area : areas)
                area.translate(plate_shift);
        return dst;
    };
    if (objectBrimAreasByInstanceOut != nullptr)
        *objectBrimAreasByInstanceOut = translate_area_map(brimAreaMap);

    for (auto iter = brimAreaMap.begin(); iter != brimAreaMap.end(); ++iter) {
        if (!iter->second.empty()) {
            ExtrusionEntityCollection brim = makeBrimInfill(iter->second, print, islands_area);
            brimMap[iter->first.object_id].append(brim.entities);
            brimMapByInstance.emplace(iter->first, std::move(brim));
        };
    }
}
}
