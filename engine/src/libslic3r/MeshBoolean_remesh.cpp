#include "MeshBoolean_cgal.hpp"

#include <CGAL/Polygon_mesh_processing/connected_components.h>
#include <CGAL/Polygon_mesh_processing/detect_features.h>
#include <CGAL/Polygon_mesh_processing/measure.h>
#include <CGAL/Polygon_mesh_processing/remesh.h>
#include <CGAL/Surface_mesh_parameterization/LSCM_parameterizer_3.h>
#include <CGAL/Surface_mesh_parameterization/parameterize.h>
#include <CGAL/property_map.h>

namespace Slic3r::MeshBoolean::cgal {

namespace CGALProc    = CGAL::Polygon_mesh_processing;
namespace CGALParams  = CGAL::parameters;

indexed_triangle_set remesh_isotropic(const indexed_triangle_set &mesh, double target_edge_length,
                                      unsigned n_iterations, double sharp_angle_deg,
                                      unsigned n_relaxation_steps)
{
    if (mesh.indices.empty() || target_edge_length <= 0.0)
        return mesh;

    SurfaceMesh cgal_mesh;
    triangle_mesh_to_cgal(mesh.vertices, mesh.indices, cgal_mesh);
    if (cgal_mesh.is_empty() || cgal_mesh.number_of_faces() == 0)
        return mesh;

    if (cgal_mesh.number_of_faces() != mesh.indices.size())
        return mesh;

    using edge_descriptor = boost::graph_traits<SurfaceMesh>::edge_descriptor;
    try {
        auto ecm = cgal_mesh.add_property_map<edge_descriptor, bool>("e:is_constrained", false).first;
        if (sharp_angle_deg > 0.0)
            CGALProc::detect_sharp_edges(cgal_mesh, sharp_angle_deg, ecm);
        for (edge_descriptor e : edges(cgal_mesh)) {
            const auto h = halfedge(e, cgal_mesh);
            if (is_border(h, cgal_mesh) || is_border(opposite(h, cgal_mesh), cgal_mesh))
                put(ecm, e, true);
        }

        std::vector<edge_descriptor> constrained;
        for (edge_descriptor e : edges(cgal_mesh))
            if (get(ecm, e))
                constrained.push_back(e);
        if (!constrained.empty())
            CGALProc::split_long_edges(constrained, target_edge_length, cgal_mesh,
                                       CGALParams::edge_is_constrained_map(ecm));

        CGALProc::isotropic_remeshing(faces(cgal_mesh), target_edge_length, cgal_mesh,
                                      CGALParams::number_of_iterations(n_iterations)
                                          .number_of_relaxation_steps(n_relaxation_steps)
                                          .edge_is_constrained_map(ecm)
                                          .protect_constraints(true));
    } catch (const std::exception &) {
        return mesh;
    }
    if (cgal_mesh.number_of_faces() == 0)
        return mesh;

    cgal_mesh.collect_garbage();
    return cgal_to_indexed_triangle_set(cgal_mesh);
}

std::optional<std::vector<Vec2f>> parameterize_lscm(const indexed_triangle_set &mesh)
{
    namespace SMP = CGAL::Surface_mesh_parameterization;

    if (mesh.indices.empty())
        return std::nullopt;

    SurfaceMesh cgal_mesh;
    triangle_mesh_to_cgal(mesh.vertices, mesh.indices, cgal_mesh);

    using vertex_descriptor   = boost::graph_traits<SurfaceMesh>::vertex_descriptor;
    using halfedge_descriptor = boost::graph_traits<SurfaceMesh>::halfedge_descriptor;

    {
        std::vector<std::size_t> component_id(num_faces(cgal_mesh));
        const std::size_t        num_components = CGAL::Polygon_mesh_processing::connected_components(
            cgal_mesh, CGAL::make_property_map(component_id));
        if (num_components != 1)
            return std::nullopt;
    }

    const halfedge_descriptor border = CGAL::Polygon_mesh_processing::longest_border(cgal_mesh).first;
    if (border == halfedge_descriptor())
        return std::nullopt;
    {
        std::size_t border_halfedges = 0;
        for (halfedge_descriptor h : halfedges(cgal_mesh))
            if (is_border(h, cgal_mesh))
                ++border_halfedges;
        std::size_t loop_length = 0;
        halfedge_descriptor h = border;
        do {
            ++loop_length;
            h = next(h, cgal_mesh);
        } while (h != border && loop_length <= border_halfedges);
        if (loop_length != border_halfedges)
            return std::nullopt;
    }

    using Point_2 = EpicKernel::Point_2;
    using UV_pmap = SurfaceMesh::Property_map<vertex_descriptor, Point_2>;
    UV_pmap uv_map = cgal_mesh.add_property_map<vertex_descriptor, Point_2>("h:uv", Point_2(0, 0)).first;

    using Parameterizer = SMP::LSCM_parameterizer_3<SurfaceMesh>;
    const SMP::Error_code err = SMP::parameterize(cgal_mesh, Parameterizer(), border, uv_map);
    if (err != SMP::OK)
        return std::nullopt;

    std::vector<Vec2f> result(mesh.vertices.size(), Vec2f::Zero());
    for (vertex_descriptor vd : vertices(cgal_mesh)) {
        const std::size_t idx = std::size_t(vd);
        if (idx < result.size()) {
            const Point_2 &uv = uv_map[vd];
            result[idx]        = Vec2f(float(uv.x()), float(uv.y()));
        }
    }
    return result;
}

}
