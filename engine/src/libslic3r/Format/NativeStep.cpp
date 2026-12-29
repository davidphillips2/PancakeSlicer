#include "NativeStep.hpp"
#include "../ClipperUtils.hpp"
#include "../ExtrusionEntity.hpp"
#include "../Nonplanar/HeightField.hpp"
#include "../Print.hpp"
#include "STEP.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Curve2d.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <Geom_Surface.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <STEPControl_Reader.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Elips.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <tbb/enumerable_thread_specific.h>
#include <tbb/parallel_for.h>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <map>
#include <mutex>
#include <sstream>

namespace Slic3r {
namespace {
std::mutex bindings_mutex;
std::map<const PrintObject *, NativeStep *> bindings;
std::atomic<bool> active{false};

constexpr double deflection = 0.005;

struct Edge
{
    Vec2d a, b, center = Vec2d::Zero();
    double sweep = 0.;
    bool sampled = false;
};

struct Wire
{
    std::vector<Edge> edges;
    bool ccw;
};

struct Section
{
    size_t fallbacks = 0;
    ExPolygons polygons;
    std::vector<Wire> wires;
    size_t lines = 0, arcs = 0, sampled = 0;
};

Vec2d xy(const gp_Pnt &p) { return {p.X(), p.Y()}; }

constexpr double z_tolerance = 1e-6;

struct Face
{
    TopoDS_Face shape;
    double low, high;
    bool constant;
};

std::vector<Face> scan_faces(const TopoDS_Shape &solid)
{
    std::vector<Face> faces;
    for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next()) {
        const auto &face = TopoDS::Face(it.Current());
        Bnd_Box box;
        BRepBndLib::AddOptimal(face, box, false, false);
        BRepAdaptor_Surface surface(face);
        const auto type = surface.GetType();
        const bool constant =
            (type == GeomAbs_Plane && std::abs(surface.Plane().Axis().Direction().Z()) < 1e-12) ||
            (type == GeomAbs_Cylinder && surface.Cylinder().Axis().Direction().IsParallel(gp::DZ(), 1e-12)) ||
            (type == GeomAbs_SurfaceOfExtrusion && surface.Direction().IsParallel(gp::DZ(), 1e-12));
        faces.push_back({face, box.CornerMin().Z(), box.CornerMax().Z(), constant});
    }
    return faces;
}

std::vector<size_t> plan_sections(const std::vector<Face> &faces, const std::vector<float> &zs, std::vector<float> &cuts)
{
    struct Interval {
        int varying = 0;
        size_t index = size_t(-1);
    };
    std::map<double, Interval> intervals;
    for (const Face &face : faces) {
        intervals[face.low - z_tolerance].varying++;
        intervals[face.high + z_tolerance].varying--;
        if (face.constant && face.high - face.low > 2. * z_tolerance) {
            intervals[face.low + z_tolerance].varying--;
            intervals[face.high - z_tolerance].varying++;
        }
    }
    int active = 0;
    for (auto &[z, interval] : intervals) {
        active += interval.varying;
        interval.varying = active;
    }
    std::vector<size_t> indices;
    for (float z : zs) {
        auto it = intervals.upper_bound(z);
        if (it != intervals.begin()) {
            Interval &interval = std::prev(it)->second;
            if (interval.varying == 0) {
                if (interval.index != size_t(-1)) {
                    indices.push_back(interval.index);
                    continue;
                }
                interval.index = cuts.size();
            }
        }
        indices.push_back(cuts.size());
        cuts.push_back(z);
    }
    return indices;
}

using Shapes = NCollection_HSequence<TopoDS_Shape>;

bool plane_edges(const Face &face, double z, Shapes &edges)
{
    std::vector<gp_Pnt> points;
    for (TopExp_Explorer it(face.shape, TopAbs_EDGE); it.More(); it.Next()) {
        BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
        if (curve.GetType() != GeomAbs_Line)
            return false;
        const gp_Pnt a = curve.Value(curve.FirstParameter()), b = curve.Value(curve.LastParameter());
        if (std::abs(a.Z() - z) <= z_tolerance || std::abs(b.Z() - z) <= z_tolerance)
            return false;
        if ((a.Z() < z) != (b.Z() < z))
            points.emplace_back(a.XYZ() + (b.XYZ() - a.XYZ()) * ((z - a.Z()) / (b.Z() - a.Z())));
    }
    if (points.empty() || points.size() % 2)
        return false;
    const gp_Dir direction = BRepAdaptor_Surface(face.shape).Plane().Axis().Direction().Crossed(gp::DZ());
    std::sort(points.begin(), points.end(), [&](const gp_Pnt &a, const gp_Pnt &b) {
        return a.XYZ().Dot(direction.XYZ()) < b.XYZ().Dot(direction.XYZ());
    });
    for (size_t i = 0; i < points.size(); i += 2)
        if (points[i].Distance(points[i + 1]) < z_tolerance)
            return false;
    for (size_t i = 0; i < points.size(); i += 2)
        edges.Append(BRepBuilderAPI_MakeEdge(points[i], points[i + 1]).Edge());
    return true;
}

bool rectangular_trim(const BRepAdaptor_Surface &surface)
{
    const auto &face = surface.Face();
    const double u0 = surface.FirstUParameter(), u1 = surface.LastUParameter();
    const double v0 = surface.FirstVParameter(), v1 = surface.LastVParameter();
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const auto &edge = TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge))
            continue;
        BRepAdaptor_Curve2d uv(edge, face);
        if (uv.GetType() == GeomAbs_Line) {
            const gp_Pnt2d a = uv.Value(uv.FirstParameter()), b = uv.Value(uv.LastParameter());
            auto on_limit = [](double x, double y, double lo, double hi) {
                return std::abs(x - y) < 1e-9 && std::min(std::abs(x - lo), std::abs(x - hi)) < 1e-9;
            };
            if (on_limit(a.X(), b.X(), u0, u1) || on_limit(a.Y(), b.Y(), v0, v1))
                continue;
        }
        BRepAdaptor_Curve curve(edge);
        if (surface.GetType() == GeomAbs_Sphere && curve.GetType() == GeomAbs_Circle &&
            curve.Circle().Axis().Direction().IsParallel(gp::DZ(), 1e-12)) {
            const double z = curve.Circle().Location().Z();
            if (std::min(std::abs(surface.Value(u0, v0).Z() - z), std::abs(surface.Value(u0, v1).Z() - z)) < z_tolerance)
                continue;
        }
        return false;
    }
    return true;
}

bool analytic_edges(const Face &face, double z, Shapes &edges)
{
    const BRepAdaptor_Surface surface(face.shape);
    const double u = surface.FirstUParameter();
    double v;
    switch (surface.GetType()) {
    case GeomAbs_Plane:
        return plane_edges(face, z, edges);
    case GeomAbs_Cylinder:
        if (!face.constant)
            return false;
        v = (z - surface.Cylinder().Location().Z()) / surface.Cylinder().Axis().Direction().Z();
        break;
    case GeomAbs_Cone: {
        const gp_Cone cone = surface.Cone();
        if (!cone.Axis().Direction().IsParallel(gp::DZ(), 1e-12))
            return false;
        v = (z - cone.Location().Z()) / (cone.Axis().Direction().Z() * std::cos(cone.SemiAngle()));
        break;
    }
    case GeomAbs_Sphere: {
        const gp_Sphere sphere = surface.Sphere();
        if (!sphere.Position().Direction().IsParallel(gp::DZ(), 1e-12))
            return false;
        v = std::asin((z - sphere.Location().Z()) / (sphere.Position().Direction().Z() * sphere.Radius()));
        break;
    }
    case GeomAbs_SurfaceOfExtrusion: {
        if (!face.constant)
            return false;
        const auto base = surface.BasisCurve();
        if (base->GetType() != GeomAbs_Ellipse || !base->Ellipse().Axis().Direction().IsParallel(gp::DZ(), 1e-12))
            return false;
        v = (z - surface.Value(u, 0.).Z()) / surface.Direction().Z();
        break;
    }
    default:
        return false;
    }
    if (!(v > surface.FirstVParameter() && v < surface.LastVParameter()) || !rectangular_trim(surface))
        return false;
    auto curve = BRep_Tool::Surface(face.shape)->VIso(v);
    BRepBuilderAPI_MakeEdge edge(curve, u, surface.LastUParameter());
    if (!edge.IsDone())
        return false;
    edges.Append(edge.Edge());
    return true;
}

void occt_edges(const TopoDS_Shape &shape, double z, Shapes &edges)
{
    BRepAlgoAPI_Section cut(shape, gp_Pln(gp_Pnt(0, 0, z), gp::DZ()), false);
    cut.SetNonDestructive(true);
    cut.Build();
    if (!cut.IsDone())
        throw SlicingError("STEP plane intersection failed at Z " + std::to_string(z));
    for (TopExp_Explorer it(cut.Shape(), TopAbs_EDGE); it.More(); it.Next())
        edges.Append(it.Current());
}

Section section(const TopoDS_Shape &shape, const std::vector<Face> &faces, double z)
{
    Handle(Shapes) edges = new Shapes;
    Section out;
    for (const Face &face : faces) {
        if (z < face.low - z_tolerance || z > face.high + z_tolerance)
            continue;
        if (z <= face.low + z_tolerance || z >= face.high - z_tolerance) {
            edges->Clear();
            occt_edges(shape, z, *edges);
            out.fallbacks = 1;
            break;
        }
        if (!analytic_edges(face, z, *edges)) {
            occt_edges(face.shape, z, *edges);
            ++out.fallbacks;
        }
    }
    if (edges->IsEmpty())
        return out;
    const auto wires = ShapeAnalysis_FreeBounds::ConnectEdgesToWires(edges, 1e-6, false);
    Polygons rings;
    int visited = 0;
    for (int i = 1; i <= wires->Length(); ++i) {
        Wire wire;
        Points points;
        for (BRepTools_WireExplorer it(TopoDS::Wire(wires->Value(i))); it.More(); it.Next()) {
            ++visited;
            const BRepAdaptor_Curve curve(it.Current());
            const bool reverse = it.Orientation() == TopAbs_REVERSED;
            const double a = reverse ? curve.LastParameter() : curve.FirstParameter();
            const double b = reverse ? curve.FirstParameter() : curve.LastParameter();
            Edge edge{xy(curve.Value(a)), xy(curve.Value(b))};
            auto add = [&](const Vec2d &p) {
                const Point q = Point::new_scale(p);
                if (points.empty() || points.back() != q)
                    points.push_back(q);
            };
            if (!wire.edges.empty() && (wire.edges.back().b - edge.a).norm() > 1e-5)
                throw SlicingError("Disconnected STEP edges at Z " + std::to_string(z));
            add(edge.a);
            if (curve.GetType() == GeomAbs_Circle) {
                const gp_Circ circle = curve.Circle();
                edge.center = xy(circle.Location());
                edge.sweep = (b - a) * (circle.Axis().Direction().Z() < 0 ? -1. : 1.);
                const double step = 4. * std::asin(std::sqrt(std::min(0.5, 0.5 * deflection / circle.Radius())));
                const int n = std::max(3, int(std::ceil(std::abs(edge.sweep) / step)));
                for (int j = 1; j < n; ++j)
                    add(xy(curve.Value(a + (b - a) * j / n)));
                ++out.arcs;
            } else if (curve.GetType() == GeomAbs_Line) {
                ++out.lines;
            } else {
                GCPnts_TangentialDeflection samples(curve, 0.05, deflection, 3);
                edge.sampled = true;
                for (int j = 2; j < samples.NbPoints(); ++j) {
                    const Vec2d p = xy(samples.Value(reverse ? samples.NbPoints() + 1 - j : j));
                    if ((p - edge.a).norm() < 1e-6)
                        continue;
                    add(p);
                    Edge segment = edge;
                    segment.b = p;
                    wire.edges.push_back(segment);
                    edge.a = p;
                }
                ++out.sampled;
            }
            wire.edges.push_back(edge);
        }
        if (wire.edges.empty() || (wire.edges.front().a - wire.edges.back().b).norm() > 1e-5)
            throw SlicingError("Open STEP section at Z " + std::to_string(z));
        if (points.size() > 1 && points.front() == points.back())
            points.pop_back();
        if (points.size() < 3)
            throw SlicingError("Degenerate STEP section at Z " + std::to_string(z));
        rings.emplace_back(std::move(points));
        wire.ccw = rings.back().is_counter_clockwise();
        out.wires.push_back(std::move(wire));
    }
    if (visited != edges->Length())
        throw SlicingError("Incomplete STEP section at Z " + std::to_string(z));
    out.polygons = union_ex(rings, pftEvenOdd);
    return out;
}
}

struct NativeStep::Data
{
    const PrintObject *object = nullptr;
    TopoDS_Shape solid;
    std::vector<Face> faces;
    std::map<float, std::shared_ptr<const Section>> sections;
    size_t cuts = 0, fallbacks = 0;
    bool guide = false;
    double height = 0.;
    tbb::enumerable_thread_specific<std::unique_ptr<IntCurvesFace_ShapeIntersector>> rays;
    std::atomic<size_t> normals{0};
};

NativeStep::NativeStep(Model &model, const std::string &path, bool mesh_guide, double linear, double angular)
    : data(std::make_unique<Data>())
{
    try {
        TopoDS_Shape shape;
        std::unique_ptr<Step> source;
        if (mesh_guide) {
            source = std::make_unique<Step>(path);
            if (source->load() != Step::Step_Status::LOAD_SUCCESS || source->solids().size() != 1)
                throw SlicingError("Native STEP needs one solid.");
            shape = source->solids().front().solid;
        } else {
            STEPControl_Reader reader;
            if (reader.ReadFile(path.c_str()) != IFSelect_RetDone || reader.NbRootsForTransfer() != 1 ||
                reader.TransferRoots() != 1 || reader.NbShapes() != 1)
                throw SlicingError("Native STEP needs one solid.");
            shape = reader.OneShape();
        }
        TopExp_Explorer solids(shape, TopAbs_SOLID);
        if (!solids.More() || TopExp_Explorer(shape, TopAbs_FACE, TopAbs_SOLID).More())
            throw SlicingError("Native STEP needs a closed solid.");
        data->solid = solids.Current();
        solids.Next();
        if (solids.More())
            throw SlicingError("Native STEP needs one solid.");
        Bnd_Box box;
        BRepBndLib::AddOptimal(data->solid, box, false, false);
        const gp_Pnt lo = box.CornerMin(), hi = box.CornerMax();
        data->height = hi.Z() - lo.Z();
        data->guide = mesh_guide;
        if (mesh_guide) {
            bool cancel = false;
            if (source->mesh(&model, cancel, false, linear, angular) != Step::Step_Status::MESH_SUCCESS)
                throw SlicingError("Could not build the STEP guide mesh.");
        } else {
            TriangleMesh bounds = make_cube(hi.X() - lo.X(), hi.Y() - lo.Y(), data->height);
            bounds.translate(lo.X(), lo.Y(), lo.Z());
            model.add_object(boost::filesystem::path(path).filename().string().c_str(), path.c_str(), std::move(bounds));
        }
        model.add_default_instances();
    } catch (const Standard_Failure &failure) {
        throw SlicingError(std::string("STEP import failed: ") + failure.what());
    }
}

void NativeStep::bind(Print &print)
{
    if (print.objects().size() != 1 || print.get_object(0)->model_object()->volumes.size() != 1)
        throw SlicingError("Native STEP needs one volume.");
    const PrintObject *object = print.get_object(0);
    if (object->config().slicing_mode.value != SlicingMode::Regular || print.config().spiral_mode || print.config().belt_printer)
        throw SlicingError("Native STEP needs regular horizontal layers.");
    const ModelVolume &volume = *object->model_object()->volumes.front();
    const Transform3d transform = object->trafo_centered() * volume.get_matrix();
    if (!transform.linear().isIdentity())
        throw SlicingError("Native STEP needs the original orientation and scale.");
    const Vec3d shift = transform.translation() - volume.mesh().get_init_shift();
    gp_Trsf translation;
    translation.SetTranslation(gp_Vec(shift.x(), shift.y(), shift.z()));
    data->solid = BRepBuilderAPI_Transform(data->solid, translation, false).Shape();
    try {
        data->faces = scan_faces(data->solid);
    } catch (const Standard_Failure &failure) {
        throw SlicingError(std::string("STEP face scan failed: ") + failure.what());
    }
    std::lock_guard<std::mutex> lock(bindings_mutex);
    if (!bindings.emplace(object, this).second)
        throw SlicingError("STEP solid is already bound to this print.");
    data->object = object;
    active = true;
}

NativeStep::~NativeStep()
{
    std::lock_guard<std::mutex> lock(bindings_mutex);
    bindings.erase(data->object);
    active = !bindings.empty();
}

NativeStep *NativeStep::find(const PrintObject *object)
{
    if (!active)
        return nullptr;
    std::lock_guard<std::mutex> lock(bindings_mutex);
    auto it = bindings.find(object);
    return it == bindings.end() ? nullptr : it->second;
}

std::vector<ExPolygons> NativeStep::slice(const std::vector<float> &zs, const std::function<void()> &cancel, bool keep_curves)
{
    std::vector<float> cuts;
    const auto indices = plan_sections(data->faces, zs, cuts);
    std::vector<std::shared_ptr<Section>> layers(cuts.size());
    tbb::parallel_for(size_t(0), cuts.size(), [&](size_t i) {
        cancel();
        try {
            layers[i] = std::make_shared<Section>(section(data->solid, data->faces, cuts[i]));
        } catch (const Standard_Failure &failure) {
            throw SlicingError(std::string("STEP section failed: ") + failure.what());
        }
    });
    if (keep_curves) {
        data->sections.clear();
        data->cuts = cuts.size();
        data->fallbacks = 0;
        for (const auto &layer : layers)
            data->fallbacks += layer->fallbacks;
    }
    std::vector<ExPolygons> result(zs.size());
    std::vector<size_t> uses(cuts.size());
    for (size_t index : indices)
        ++uses[index];
    for (size_t i = 0; i < zs.size(); ++i) {
        auto &layer = layers[indices[i]];
        if (--uses[indices[i]] == 0)
            result[i] = std::move(layer->polygons);
        else
            result[i] = layer->polygons;
        if (keep_curves)
            data->sections.insert_or_assign(zs[i], layer);
    }
    return result;
}

std::string NativeStep::summary() const
{
    size_t lines = 0, arcs = 0, sampled = 0;
    for (const auto &[z, layer] : data->sections) {
        lines += layer->lines;
        arcs += layer->arcs;
        sampled += layer->sampled;
    }
    std::ostringstream out;
    out << "native_step layers " << data->sections.size() << " lines " << lines << " arcs " << arcs << " sampled " << sampled
        << " cuts " << data->cuts << " fallbacks " << data->fallbacks << " normals " << data->normals << " mesh_guide " << data->guide;
    return out.str();
}

bool NativeStep::top_at(double x, double y, double &z, Vec3d &normal)
{
    try {
        auto &ray = data->rays.local();
        if (!ray) {
            ray = std::make_unique<IntCurvesFace_ShapeIntersector>();
            ray->Load(data->solid, 1e-7);
        }
        ray->Perform(gp_Lin(gp_Pnt(x, y, data->height + 1.), gp_Dir(0, 0, -1)), 0., data->height + 2.);
        if (!ray->IsDone() || !ray->NbPnt())
            return false;
        const TopoDS_Face &face = ray->Face(1);
        BRepAdaptor_Surface surface(face);
        BRepLProp_SLProps props(surface, ray->UParameter(1), ray->VParameter(1), 1, 1e-9);
        if (!props.IsNormalDefined())
            return false;
        const gp_Dir n = props.Normal();
        normal = Vec3d(n.X(), n.Y(), n.Z()) * (face.Orientation() == TopAbs_REVERSED ? -1. : 1.);
        z = ray->Pnt(1).Z();
        ++data->normals;
        return true;
    } catch (const Standard_Failure &failure) {
        throw SlicingError(std::string("STEP surface query failed: ") + failure.what());
    }
}

Nonplanar::HeightField NativeStep::top_surface(const Nonplanar::HeightField &grid, double z_offset, const std::function<void()> &cancel)
{
    Nonplanar::HeightField top = grid;
    tbb::parallel_for(0, top.ny(), [&](int iy) {
        cancel();
        for (int ix = 0; ix < top.nx(); ++ix) {
            const Vec2d p = top.node(ix, iy);
            Vec3d n;
            double z;
            top.at(ix, iy) = top_at(p.x(), p.y(), z, n) && n.z() > 0.05 ? float(z + z_offset) : Nonplanar::HeightField::NoData;
        }
    });
    return top;
}
namespace {
double cross2(const Vec2d &a, const Vec2d &b)
{
    return a.x() * b.y() - a.y() * b.x();
}

double length_mm(const Edge &e)
{
    return e.sweep == 0. ? (e.b - e.a).norm() : std::abs(e.sweep) * (e.a - e.center).norm();
}

Vec2d along(const Edge &e, double t)
{
    if (e.sweep == 0.)
        return e.a + t * (e.b - e.a);
    return e.center + Eigen::Rotation2Dd(t * e.sweep) * (e.a - e.center);
}

double closest(const Edge &e, const Vec2d &p)
{
    if (e.sweep == 0.) {
        const Vec2d d = e.b - e.a;
        return std::clamp((p - e.a).dot(d) / d.squaredNorm(), 0., 1.);
    }
    const Vec2d a = e.a - e.center, b = p - e.center;
    double angle = std::atan2(cross2(a, b), a.dot(b));
    if (angle * e.sweep < 0.)
        angle += std::copysign(2. * PI, e.sweep);
    if (std::abs(angle) <= std::abs(e.sweep))
        return angle / e.sweep;
    return (p - e.a).squaredNorm() < (p - e.b).squaredNorm() ? 0. : 1.;
}

bool inset_wire(std::vector<Edge> &edges, double left)
{
    for (Edge &e : edges) {
        if (length_mm(e) < 1e-6)
            return false;
        if (e.sweep != 0.) {
            const double delta = e.sweep > 0. ? left : -left;
            if ((e.a - e.center).norm() <= delta + 0.01)
                return false;
            e.a -= delta * (e.a - e.center).normalized();
            e.b -= delta * (e.b - e.center).normalized();
        } else {
            const Vec2d d = (e.b - e.a).normalized();
            const Vec2d shift = left * Vec2d(-d.y(), d.x());
            e.a += shift;
            e.b += shift;
        }
    }
    for (size_t i = 0; i < edges.size(); ++i) {
        Edge &prev = edges[i], &next = edges[(i + 1) % edges.size()];
        const double gap = (prev.b - next.a).norm();
        if (gap < 1e-5)
            continue;
        if (prev.sweep != 0. || next.sweep != 0.) {
            if (gap > 0.005 || !(prev.sampled || next.sampled))
                return false;
            if (prev.sampled)
                prev.b = next.a;
            else
                next.a = prev.b;
            continue;
        }
        const Vec2d u = prev.b - prev.a, v = next.b - next.a;
        if (std::abs(cross2(u, v)) < 1e-10)
            return false;
        const Vec2d joint = prev.a + u * (cross2(next.a - prev.a, v) / cross2(u, v));
        if ((joint - prev.a).dot(u) <= 0. || (next.b - joint).dot(v) <= 0.)
            return false;
        prev.b = next.a = joint;
    }
    return std::all_of(edges.begin(), edges.end(), [](const Edge &e) { return length_mm(e) > 1e-6; });
}

bool match_wall(const std::vector<Edge> &edges, const Points3 &points, double gap, size_t &start, double &t)
{
    constexpr double tolerance = 0.015;
    double best = tolerance, length = -gap;
    const Vec2d seam = unscale(points.front().to_point());
    for (size_t i = 0; i < edges.size(); ++i) {
        length += length_mm(edges[i]);
        const double at = closest(edges[i], seam);
        const double error = (seam - along(edges[i], at)).norm();
        if (error < best) {
            best = error;
            start = i;
            t = at;
        }
    }
    if (best == tolerance || length <= 0.)
        return false;
    double distance = t * length_mm(edges[start]), walked = 0.;
    size_t edge = start;
    for (size_t i = 1; i < points.size(); ++i) {
        const Vec2d p = unscale(points[i].to_point());
        const double ds = (p - unscale(points[i - 1].to_point())).norm();
        distance += ds;
        walked += ds;
        if (walked > length + 2. * tolerance)
            return false;
        while (distance > length_mm(edges[edge])) {
            distance -= length_mm(edges[edge]);
            edge = (edge + 1) % edges.size();
        }
        if ((along(edges[edge], distance / length_mm(edges[edge])) - p).norm() > 2. * tolerance)
            return false;
    }
    return std::abs(walked - length) < 2. * tolerance;
}

Polyline3 wall_path(const std::vector<Edge> &edges, size_t start, double t, double gap)
{
    Polyline3 path;
    double remaining = -gap;
    for (const Edge &e : edges)
        remaining += length_mm(e);
    path.points.emplace_back(Point::new_scale(along(edges[start], t)));
    for (size_t i = 0; i <= edges.size() && remaining > 1e-6; ++i) {
        const Edge &e = edges[(start + i) % edges.size()];
        const double len = length_mm(e);
        const double end = edges.size() == 1 ? t + remaining / len : std::min(1., t + remaining / len);
        const double sweep = (end - t) * e.sweep;
        const int pieces = std::max(1, int(std::ceil(std::abs(sweep) / PI - 1e-10)));
        for (int j = 0; j < pieces; ++j) {
            const size_t first = path.points.size() - 1;
            const double from = t + (end - t) * j / pieces, to = t + (end - t) * (j + 1) / pieces;
            if ((to - from) * len < 0.001)
                continue;
            const double step = e.sweep == 0. ? len : std::sqrt(8. * deflection * (e.a - e.center).norm());
            const int n = std::max(1, int(std::ceil((to - from) * len / step)));
            for (int k = 1; k <= n; ++k)
                path.points.emplace_back(Point::new_scale(along(e, from + (to - from) * k / n)));
            PathFittingData move{first, path.points.size() - 1, EMovePathType::Linear_move, ArcSegment()};
            if (e.sweep != 0. && (to - from) * len >= 0.01) {
                move.path_type = e.sweep > 0. ? EMovePathType::Arc_move_ccw : EMovePathType::Arc_move_cw;
                move.arc_data = ArcSegment(Point::new_scale(e.center), scale_((e.a - e.center).norm()),
                                           path.points[first].to_point(), path.points.back().to_point(),
                                           e.sweep > 0. ? ArcDirection::Arc_Dir_CCW : ArcDirection::Arc_Dir_CW);
                if (!move.arc_data.is_valid() || std::abs(move.arc_data.angle_radians) > PI + 1e-4)
                    return {};
            }
            if (move.is_linear_move() && !path.fitting_result.empty() && path.fitting_result.back().is_linear_move())
                path.fitting_result.back().end_point_index = move.end_point_index;
            else
                path.fitting_result.push_back(move);
        }
        remaining -= (end - t) * len;
        t = 0.;
    }
    return path;
}
}

void NativeStep::restore_wall(ExtrusionPath &path, double z, bool hole, double gap)
{
    const auto layer = data->sections.find(float(z));
    const Points3 &points = path.polyline.points;
    if (layer == data->sections.end() || points.size() < 3 || path.z_contoured || path.nonplanar_source ||
        path.is_force_no_extrusion() || path.role() != erExternalPerimeter || path.width <= 0.)
        return;
    const bool ccw = Polygon(path.polyline.to_polyline().points).is_counter_clockwise();
    for (const Wire &wire : layer->second->wires) {
        std::vector<Edge> edges = wire.edges;
        if (!inset_wire(edges, (wire.ccw != hole ? 0.5 : -0.5) * path.width))
            continue;
        if (wire.ccw != ccw) {
            std::reverse(edges.begin(), edges.end());
            for (auto &e : edges) {
                std::swap(e.a, e.b);
                e.sweep = -e.sweep;
            }
        }
        size_t start = 0;
        double t = 0.;
        if (!match_wall(edges, points, gap, start, t))
            continue;
        Polyline3 wall = wall_path(edges, start, t, gap);
        if (wall.fitting_result.empty())
            continue;
        path.polyline = std::move(wall);
        return;
    }
}
}
