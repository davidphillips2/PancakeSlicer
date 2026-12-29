#ifndef slic3r_MeshEdges_hpp_
#define slic3r_MeshEdges_hpp_

#include "TriangleMesh.hpp"

#include <vector>

namespace Slic3r {

std::vector<Vec3i32> its_face_edge_ids(const indexed_triangle_set &its, const std::vector<bool> *face_mask, std::vector<Vec2i32> &edge_corners);

}

#endif
