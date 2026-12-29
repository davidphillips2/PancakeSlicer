#include "MeshBoolean_cgal.hpp"
#include "Exception.hpp"

#include <CGAL/Polygon_mesh_processing/manifoldness.h>
#include <CGAL/Polygon_mesh_processing/orient_polygon_soup.h>
#include <CGAL/Polygon_mesh_processing/orientation.h>
#include <CGAL/Polygon_mesh_processing/polygon_soup_to_polygon_mesh.h>
#include <CGAL/Polygon_mesh_processing/repair.h>
#include <CGAL/Polygon_mesh_processing/repair_degeneracies.h>
#include <CGAL/Polygon_mesh_processing/repair_polygon_soup.h>
#include <CGAL/Polygon_mesh_processing/self_intersections.h>
#include <CGAL/Polygon_mesh_processing/stitch_borders.h>
#include <CGAL/Polygon_mesh_processing/triangulate_hole.h>
#include <CGAL/boost/graph/Face_filtered_graph.h>
#include <CGAL/boost/graph/copy_face_graph.h>
#include <CGAL/mesh_segmentation.h>
#include <array>
#include <iterator>

namespace Slic3r::MeshBoolean::cgal {

namespace CGALProc = CGAL::Polygon_mesh_processing;

static void triangle_mesh_to_cgal(const TriangleMesh& M, SurfaceMesh& out)
{
    using Index3 = std::array<size_t, 3>;

    if (M.empty()) return;

    std::vector<SurfaceMesh::Point> points;
    std::vector<Index3> indices;
    points.reserve(M.its.vertices.size());
    indices.reserve(M.its.indices.size());
    for (auto& v : M.its.vertices) points.emplace_back(v.x(), v.y(), v.z());
    for (auto& _f : M.its.indices) {
        auto f = _f.cast<size_t>();
        indices.emplace_back(Index3{ f(0), f(1), f(2) });
    }

    CGALProc::orient_polygon_soup(points, indices);
    CGALProc::polygon_soup_to_polygon_mesh(points, indices, out);

    unsigned index = 0;
    for (auto face : out.faces()) face = CGAL::SM_Face_index(index++);

    if (CGAL::is_closed(out))
        CGALProc::orient_to_bound_a_volume(out);
    else
        throw Slic3r::RuntimeError("Mesh not watertight");
}

static TriangleMesh cgal_to_triangle_mesh(const SurfaceMesh &cgalmesh)
{
    indexed_triangle_set its = cgal_to_indexed_triangle_set(cgalmesh);
    return TriangleMesh(std::move(its));
}

static void segment(const SurfaceMesh& src, std::vector<SurfaceMesh>& dst, double smoothing_alpha, int segment_number)
{
    typedef boost::graph_traits<SurfaceMesh>::face_descriptor face_descriptor;
    typedef SurfaceMesh::Property_map<face_descriptor, double> Facet_double_map;
    typedef CGAL::Face_filtered_graph<SurfaceMesh> Filtered_graph;

    SurfaceMesh mesh = src;
    Facet_double_map sdf_property_map;

    sdf_property_map = mesh.add_property_map<face_descriptor, double>("f:sdf").first;

    CGAL::sdf_values(mesh, sdf_property_map);

    typedef SurfaceMesh::Property_map<face_descriptor, std::size_t> Facet_int_map;
    Facet_int_map segment_property_map = mesh.add_property_map<face_descriptor, std::size_t>("f:sid").first;
    std::size_t number_of_segments = CGAL::segmentation_from_sdf_values(mesh, sdf_property_map, segment_property_map, segment_number, smoothing_alpha);
    Filtered_graph segment_mesh(mesh);
    for (std::size_t id = 0; id < number_of_segments; ++id)
    {
        segment_mesh.set_selected_faces(id, segment_property_map);
        SurfaceMesh out;
        CGAL::copy_face_graph(segment_mesh, out);

        typedef boost::graph_traits<SurfaceMesh>::halfedge_descriptor      halfedge_descriptor;
        std::vector<halfedge_descriptor> border_cycles;
        CGAL::extract_boundary_cycles(out, std::back_inserter(border_cycles));
        for (halfedge_descriptor h : border_cycles)
        {
            std::vector<face_descriptor>  patch_facets;
            CGAL::Polygon_mesh_processing::triangulate_hole(out, h, CGAL::parameters::default_values().face_output_iterator(std::back_inserter(patch_facets)));
        }

        dst.emplace_back(std::move(out));
    }
}

std::vector<TriangleMesh> segment(const TriangleMesh& src, double smoothing_alpha, int segment_number)
{
    SurfaceMesh in_cgal_mesh;
    MeshBoolean::cgal::triangle_mesh_to_cgal(src, in_cgal_mesh);
    std::vector<SurfaceMesh> out_cgal_meshes;
    segment(in_cgal_mesh, out_cgal_meshes, smoothing_alpha, segment_number);

    std::vector<TriangleMesh> out_meshes;
    for (auto& outf_cgal_mesh: out_cgal_meshes)
    {
        out_meshes.emplace_back(cgal_to_triangle_mesh(outf_cgal_mesh));
    }

    return out_meshes;
}

static void merge(std::vector<SurfaceMesh>& srcs, SurfaceMesh& dst)
{
    SurfaceMesh mesh_merged;
    for (size_t i = 0; i < srcs.size(); i++)
    {
        mesh_merged.join(srcs[i]);
    }
    if (mesh_merged.is_empty() == false) {
        CGAL::Polygon_mesh_processing::stitch_borders(mesh_merged);
        dst = std::move(mesh_merged);
    }
}

TriangleMesh merge(std::vector<TriangleMesh> meshes)
{
    std::vector<SurfaceMesh> srcs(meshes.size());
    for (size_t i = 0; i < meshes.size(); i++)
    {
        MeshBoolean::cgal::triangle_mesh_to_cgal(meshes[i], srcs[i]);
    }
    SurfaceMesh dst;
    merge(srcs, dst);
    return cgal_to_triangle_mesh(dst);
}

bool repair(TriangleMesh& mesh, RepairedMeshErrors* repaired_errors, std::string* error)
{
    namespace PMP = CGAL::Polygon_mesh_processing;

    if (mesh.empty())
        return true;

    try {
        std::vector<SurfaceMesh::Point>         points;
        std::vector<std::vector<std::size_t>> polygons;

        points.reserve(mesh.its.vertices.size());
        polygons.reserve(mesh.its.indices.size());

        for (const auto& v : mesh.its.vertices)
            points.emplace_back(v.x(), v.y(), v.z());

        for (const auto& f : mesh.its.indices)
            polygons.push_back({size_t(f[0]), size_t(f[1]), size_t(f[2])});

        PMP::repair_polygon_soup(points, polygons);
        PMP::orient_polygon_soup(points, polygons);

        SurfaceMesh cgal_mesh;
        PMP::polygon_soup_to_polygon_mesh(points, polygons, cgal_mesh);

        PMP::remove_degenerate_faces(cgal_mesh);
        PMP::remove_isolated_vertices(cgal_mesh);

        PMP::duplicate_non_manifold_vertices(cgal_mesh);

        if (!CGAL::is_closed(cgal_mesh)) {
            using halfedge_descriptor = boost::graph_traits<SurfaceMesh>::halfedge_descriptor;

            std::vector<halfedge_descriptor> borders;
            CGAL::extract_boundary_cycles(cgal_mesh, std::back_inserter(borders));

            for (halfedge_descriptor h : borders) {
                PMP::triangulate_and_refine_hole(cgal_mesh, h);
            }
        }

        if (!CGAL::is_closed(cgal_mesh)) {
            if (error)
                *error = "Repair failed: mesh still open after hole filling.";
            return false;
        }

        if (cgal_mesh.is_empty() || PMP::does_self_intersect(cgal_mesh)) {
            if (error)
                *error = "Repair failed: mesh is empty or self-intersecting after hole filling.";
            return false;
        }
        PMP::orient_to_bound_a_volume(cgal_mesh);

        indexed_triangle_set its = cgal_to_indexed_triangle_set(cgal_mesh);

        RepairedMeshErrors errs{};
        errs.facets_removed = 0;
        errs.edges_fixed    = 0;

        mesh = TriangleMesh(std::move(its), errs);

        if (repaired_errors)
            *repaired_errors = errs;

        return true;
    } catch (const std::exception& e) {
        if (error)
            *error = e.what();
        return false;
    }
}

}
