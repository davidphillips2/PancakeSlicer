#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "../Point.hpp"
#include "../TriangleMesh.hpp"

namespace Slic3r::mesh_asm {

enum class StlLoad { Unsupported, Loaded, Cancelled };

struct Lines
{
    std::unique_ptr<char[]> records;
    std::vector<size_t>     offsets;
};

#ifdef PANCAKE_X86_ASM

bool    enabled();
void    set_enabled(bool on);
StlLoad load_stl(const char *path, int header_length, const ImportstlProgressFn &progress, indexed_triangle_set &its, TriangleMeshStats &stats);
bool    bounds(const std::vector<stl_vertex> &vertices, stl_vertex &min, stl_vertex &max);
bool    volume(const indexed_triangle_set &its, float &out);
bool    face_neighbors(const indexed_triangle_set &its, std::vector<Vec3i32> &out);
bool    closed_parts(const indexed_triangle_set &its, int &parts);
bool    count_patches(const std::vector<Vec3i32> &neighbors, size_t &out);
bool    edge_ids(const indexed_triangle_set &its, const Transform3d &trafo, double tolerance, std::vector<Vec3i32> &ids, std::vector<char> &coplanar);
bool    transform(const std::vector<stl_vertex> &in, const Transform3f &trafo, std::vector<stl_vertex> &out);
bool    heights(const std::vector<stl_vertex> &vertices, const Transform3d &trafo, std::vector<double> &out);
bool    transformed_bounds(const std::vector<stl_vertex> &vertices, const Transform3d &trafo, Vec3d &min, Vec3d &max);
bool    transformed_bounds(const indexed_triangle_set &its, const Transform3f &trafo, Vec3f &min, Vec3f &max);
bool    slice(const std::vector<stl_vertex> &vertices, const std::vector<Vec3i32> &indices, const std::vector<Vec3i32> &edge_ids, const std::vector<float> &zs, Lines &out);
bool    chain(const Lines &lines, size_t layer, const std::vector<char> &coplanar, Polygons &out);

#else

inline bool    enabled() { return false; }
inline StlLoad load_stl(const char *, int, const ImportstlProgressFn &, indexed_triangle_set &, TriangleMeshStats &) { return StlLoad::Unsupported; }
inline bool    bounds(const std::vector<stl_vertex> &, stl_vertex &, stl_vertex &) { return false; }
inline bool    volume(const indexed_triangle_set &, float &) { return false; }
inline bool    face_neighbors(const indexed_triangle_set &, std::vector<Vec3i32> &) { return false; }
inline bool    closed_parts(const indexed_triangle_set &, int &) { return false; }
inline bool    count_patches(const std::vector<Vec3i32> &, size_t &) { return false; }
inline bool    edge_ids(const indexed_triangle_set &, const Transform3d &, double, std::vector<Vec3i32> &, std::vector<char> &) { return false; }
inline bool    transform(const std::vector<stl_vertex> &, const Transform3f &, std::vector<stl_vertex> &) { return false; }
inline bool    heights(const std::vector<stl_vertex> &, const Transform3d &, std::vector<double> &) { return false; }
inline bool    transformed_bounds(const std::vector<stl_vertex> &, const Transform3d &, Vec3d &, Vec3d &) { return false; }
inline bool    transformed_bounds(const indexed_triangle_set &, const Transform3f &, Vec3f &, Vec3f &) { return false; }
inline bool    slice(const std::vector<stl_vertex> &, const std::vector<Vec3i32> &, const std::vector<Vec3i32> &, const std::vector<float> &, Lines &) { return false; }
inline bool    chain(const Lines &, size_t, const std::vector<char> &, Polygons &) { return false; }

#endif

}
