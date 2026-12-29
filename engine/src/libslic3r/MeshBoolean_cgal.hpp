#pragma once

#include "MeshBoolean.hpp"

#undef PI
#undef L
#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Surface_mesh.h>

namespace Slic3r::MeshBoolean::cgal {

using EpicKernel = CGAL::Exact_predicates_inexact_constructions_kernel;
using SurfaceMesh = CGAL::Surface_mesh<EpicKernel::Point_3>;

void triangle_mesh_to_cgal(const std::vector<stl_vertex> &vertices,
                           const std::vector<stl_triangle_vertex_indices> &indices,
                           SurfaceMesh &out);
indexed_triangle_set cgal_to_indexed_triangle_set(const SurfaceMesh &mesh);

}
