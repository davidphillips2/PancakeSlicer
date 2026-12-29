#include "FlatFaces.hpp"

#include "Layer.hpp"
#include "Model.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "TriangleMesh.hpp"
#include "asm/MeshAsm.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include <tbb/parallel_for.h>

namespace Slic3r {

void settle_flat_faces(PrintObject &object)
{
    if (object.print()->config().belt_printer.value)
        return;
    constexpr float Reach = 0.002f, MinArea = 1.f;
    struct Face { float lo, hi, area; bool up; };
    std::vector<Face> faces;
    float top = 0.f;
    for (const ModelVolume *volume : object.model_object()->volumes) {
        if (!volume->is_model_part() && !volume->is_negative_volume())
            continue;
        const Transform3f trafo = (object.trafo_centered() * volume->get_matrix()).cast<float>();
        const indexed_triangle_set &its = volume->mesh().its;
        std::vector<stl_vertex> vertices;
        if (!mesh_asm::transform(its.vertices, trafo, vertices)) {
            vertices.reserve(its.vertices.size());
            for (const stl_vertex &v : its.vertices)
                vertices.push_back(trafo * v);
        }
        constexpr size_t Block = 16384;
        struct Part { std::vector<Face> faces; float top = 0.f; };
        std::vector<Part> parts((its.indices.size() + Block - 1) / Block);
        tbb::parallel_for(size_t(0), parts.size(), [&](size_t part) {
            for (size_t i = part * Block, end = std::min(i + Block, its.indices.size()); i < end; ++i) {
                const stl_triangle_vertex_indices &f = its.indices[i];
                const Vec3f &a = vertices[f[0]], &b = vertices[f[1]], &c = vertices[f[2]];
                const float lo = std::min({ a.z(), b.z(), c.z() }), hi = std::max({ a.z(), b.z(), c.z() });
                parts[part].top = std::max(parts[part].top, hi);
                if (hi - lo < 2.f * Reach)
                    if (const Vec3f n = (b - a).cross(c - a); std::abs(n.z()) > 0.9999f * n.norm())
                        parts[part].faces.push_back({ lo, hi, 0.5f * n.norm(), n.z() > 0.f });
            }
        });
        for (const Part &part : parts) {
            if (volume->is_model_part())
                top = std::max(top, part.top);
            faces.insert(faces.end(), part.faces.begin(), part.faces.end());
        }
    }
    std::sort(faces.begin(), faces.end(), [](const Face &a, const Face &b) { return a.lo < b.lo; });
    for (Layer *layer : object.layers()) {
        const float z  = float(layer->slice_z);
        float       lo = std::numeric_limits<float>::max(), hi = -lo;
        float       below[2] = { 0.f, 0.f }, above[2] = { 0.f, 0.f };
        for (auto it = std::lower_bound(faces.begin(), faces.end(), z - 3.f * Reach, [](const Face &f, float v) { return f.lo < v; });
             it != faces.end() && it->lo <= z + Reach; ++it)
            if (it->hi >= z - Reach) {
                lo = std::min(lo, it->lo);
                hi = std::max(hi, it->hi);
                (it->lo + it->hi < 2.f * z ? below : above)[it->up] += it->area;
            }
        if (std::min(below[0], above[0]) + std::min(below[1], above[1]) + std::min(below[1], above[0]) < MinArea)
            continue;
        layer->slice_z = hi >= top || below[0] + below[1] > above[0] + above[1] ? hi + Reach : lo - Reach;
    }
}

} // namespace Slic3r
