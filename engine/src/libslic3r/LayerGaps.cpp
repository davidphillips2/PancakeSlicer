#include "LayerGaps.hpp"

#include "Layer.hpp"
#include "Model.hpp"
#include "Print.hpp"
#include "TriangleMesh.hpp"
#include "asm/MeshAsm.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

namespace Slic3r {

static bool on_shared_grid(const PrintObject &object)
{
    const Print &print = *object.print();
    return print.objects().size() > 1 && print.has_wipe_tower() && (print.enable_timelapse_print() || print.extruders(true).size() > 1);
}

static std::vector<std::pair<double, double>> air_gaps(const PrintObject &object, double height)
{
    const double     least = on_shared_grid(object) ? std::max(0.1, 0.5 * object.config().layer_height.value) : 0.1;
    constexpr double Step = 0.02;
    const size_t     count = size_t(height / Step) + 2;
    const auto       at    = [count](double z) { return std::min(size_t(std::max(z, 0.) / Step), count - 1); };
    std::vector<int>    opened(count + 1);
    std::vector<double> lowest(count, std::numeric_limits<double>::max()), highest(count);
    for (const ModelVolume *volume : object.model_object()->volumes) {
        if (!volume->is_model_part())
            continue;
        const Transform3d           trafo = object.trafo_centered() * volume->get_matrix();
        const indexed_triangle_set &its   = volume->mesh().its;
        std::vector<double>         zs;
        if (!mesh_asm::heights(its.vertices, trafo, zs)) {
            zs.resize(its.vertices.size());
            tbb::parallel_for(tbb::blocked_range<size_t>(0, zs.size(), 8192), [&](const tbb::blocked_range<size_t> &range) {
                for (size_t i = range.begin(); i < range.end(); ++i)
                    zs[i] = (trafo * its.vertices[i].cast<double>()).z();
            });
        }
        std::mutex mutex;
        const auto add = [&](size_t begin, size_t end, std::vector<int> &opened, std::vector<double> &lowest, std::vector<double> &highest) {
            for (size_t i = begin; i < end; ++i) {
                const stl_triangle_vertex_indices &f = its.indices[i];
                const auto [lo, hi] = std::minmax({ zs[f[0]], zs[f[1]], zs[f[2]] });
                if (hi < 0.)
                    continue;
                const size_t first = at(lo), last = at(hi);
                ++opened[first];
                --opened[last + 1];
                lowest[first] = std::min(lowest[first], lo);
                highest[last] = std::max(highest[last], hi);
            }
        };
        constexpr size_t Block = 32768;
        if (its.indices.size() <= Block) {
            add(0, its.indices.size(), opened, lowest, highest);
            continue;
        }
        tbb::parallel_for(tbb::blocked_range<size_t>(0, its.indices.size(), Block), [&](const tbb::blocked_range<size_t> &range) {
            std::vector<int>    part_opened(count + 1);
            std::vector<double> part_lowest(count, std::numeric_limits<double>::max()), part_highest(count);
            add(range.begin(), range.end(), part_opened, part_lowest, part_highest);
            const std::lock_guard<std::mutex> lock(mutex);
            for (size_t i = 0; i <= count; ++i)
                opened[i] += part_opened[i];
            for (size_t i = 0; i < count; ++i) {
                lowest[i]  = std::min(lowest[i], part_lowest[i]);
                highest[i] = std::max(highest[i], part_highest[i]);
            }
        });
    }
    std::vector<std::pair<double, double>> gaps;
    double                                 top = -1.;
    int                                    open = 0;
    for (size_t i = 0; i < count; ++i) {
        const bool was_open = open > 0;
        open += opened[i];
        if (was_open && open == 0)
            top = highest[i - 1];
        else if (!was_open && open > 0 && top > 0. && lowest[i] - top >= least && lowest[i] - top < WidestLayerGap)
            gaps.emplace_back(top, lowest[i]);
    }
    return gaps;
}

static void end_at(std::vector<coordf_t> &layers, double top, double tallest, bool keep_first)
{
    const auto movable = [&] { return std::min<size_t>(5, std::max<size_t>(1, layers.size() / 2 - keep_first)); };
    const double last = layers.back() - *(layers.end() - 2);
    if (last + (top - layers.back()) / movable() > tallest + EPSILON) {
        layers.push_back(layers.back());
        layers.push_back(layers.back() + last);
    }
    const size_t n = movable(), first = layers.size() - 2 * n;
    const double error = top - layers.back();
    for (size_t i = 0; i < n; ++i) {
        layers[first + 2 * i] += error * i / n;
        layers[first + 2 * i + 1] += error * (i + 1) / n;
    }
}

std::vector<coordf_t> generate_object_layers(const PrintObject &object, const SlicingParameters &params, const std::vector<coordf_t> &profile)
{
    const double height      = params.object_print_z_height();
    std::vector<std::pair<double, double>> parts;
    if (!object.print()->config().belt_printer.value && !on_shared_grid(object))
        parts = air_gaps(object, height);
    if (parts.empty())
        return generate_object_layers(params, profile, object.config().precise_z_height.value);
    parts.emplace_back(height, height);
    std::vector<coordf_t> out;
    double                base = 0.;
    for (const auto &[top, next] : parts) {
        SlicingParameters part  = params;
        part.object_print_z_min = 0.;
        part.object_print_z_max = top - base - 0.001;
        if (base > 0.)
            part.base_raft_layers = 1;
        std::vector<coordf_t> heights = profile;
        for (size_t i = 0; i < heights.size(); i += 2)
            heights[i] -= base / params.object_shrinkage_compensation_z;
        std::vector<coordf_t> layers = generate_object_layers(part, heights, false);
        if (!layers.empty())
            end_at(layers, top - base, params.max_layer_height, part.first_object_layer_height_fixed());
        for (coordf_t z : layers)
            out.push_back(base + z);
        if (next > top && !out.empty()) {
            const coordf_t below = out.back();
            out.push_back(below);
            out.push_back(next);
        }
        base = next;
    }
    return out;
}

void keep_layer_gaps_open(const PrintObject &object, const std::vector<Layer *> &layers)
{
    if (layers.empty() || object.print()->config().belt_printer.value)
        return;
    for (const auto &[top, next] : air_gaps(object, object.slicing_parameters().object_print_z_height())) {
        const double middle  = 0.5 * (top + next);
        Layer       *nearest = *std::min_element(layers.begin(), layers.end(), [middle](const Layer *a, const Layer *b) {
            return std::abs(a->slice_z - middle) < std::abs(b->slice_z - middle);
        });
        if (nearest->slice_z < top + 0.01 || nearest->slice_z > next - 0.01)
            nearest->slice_z = middle;
    }
}

bool is_layer_gap(const PrintObject &object, double from, double to)
{
    if (object.print()->config().belt_printer.value)
        return false;
    const double raft = object.slicing_parameters().object_print_z_min;
    for (const auto &[top, next] : air_gaps(object, object.slicing_parameters().object_print_z_height()))
        if (raft + top < to && raft + next > from)
            return true;
    return false;
}

const Layer *layer_rested_on(const Layer &layer)
{
    const Layer *lower = layer.lower_layer;
    return lower != nullptr && lower->lower_layer != nullptr && lower->lslices.empty() && lower->height <= WidestLayerGap ? lower->lower_layer : lower;
}

} // namespace Slic3r
