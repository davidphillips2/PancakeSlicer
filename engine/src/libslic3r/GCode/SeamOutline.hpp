#pragma once

#include "libslic3r/AABBTreeLines.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/PackedOutline.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace Slic3r::SeamPlacerImpl {

class SeamOutline {
    using Tree = AABBTreeIndirect::Tree<2, double>;
    static constexpr size_t batch = 4;

    Linesf lines;
    Tree tree;
    AABBTreeLines::PackedOutline packed;

public:
    explicit SeamOutline(Linesf &&edges) : lines(std::move(edges))
    {
        if (packed.build(lines, true))
            return;
        struct Block {
            size_t first;
            Tree::BoundingBox bounds;
            size_t idx() const { return first; }
            const Tree::BoundingBox &bbox() const { return bounds; }
            Vec2d centroid() const { return bounds.center(); }
        };
        std::vector<Block> blocks;
        blocks.reserve((lines.size() + batch - 1) / batch);
        for (size_t i = 0; i < lines.size(); i += batch) {
            Block block{i, {}};
            for (size_t j = i; j < std::min(i + batch, lines.size()); ++j)
                block.bounds.extend(lines[j].a).extend(lines[j].b);
            blocks.push_back(block);
        }
        tree.build(std::move(blocks));
    }

    template<class Visit>
    bool faces_wall(const Vec2d &point, double half_width, double inset, Visit visit) const
    {
        const double radius = 0.7 + half_width + inset, limit = radius * radius;
        const auto test = [&](const Linef &line) {
            const double d = line_alg::distance_to_squared(line, point);
            return d < limit && visit(line, d);
        };
        if (!packed.empty()) {
            const int result = packed.faces_wall(point, half_width, inset);
            return result < 0 ? std::any_of(lines.begin(), lines.end(), test) : result != 0;
        }
        if (tree.empty())
            return false;
        size_t stack[sizeof(size_t) * 8];
        size_t top = 0;
        stack[top++] = 0;
        while (top) {
            const size_t index = stack[--top];
            const auto &node = tree.node(index);
            if (!node.is_leaf()) {
                for (size_t child : {Tree::left_child_idx(index), Tree::right_child_idx(index)})
                    if (tree.node(child).bbox.squaredExteriorDistance(point) < limit)
                        stack[top++] = child;
                continue;
            }
            for (size_t i = node.idx; i < std::min(node.idx + batch, lines.size()); ++i)
                if (test(lines[i]))
                    return true;
        }
        return false;
    }
};

class SeamDistancer {
    AABBTreeLines::LinesDistancer<Linef> fallback;
    AABBTreeLines::PackedOutline packed;
    Linesf edges;

public:
    SeamDistancer() = default;

    explicit SeamDistancer(Linesf &&lines)
    {
        if (packed.build(lines))
            edges = std::move(lines);
        else
            fallback = AABBTreeLines::LinesDistancer<Linef>(std::move(lines));
    }

    bool empty() const { return packed.empty() && fallback.get_lines().empty(); }

    double nearest(const Vec2d &point) const
    {
        return packed.empty() ? fallback.distance_from_lines<false>(point) : packed.nearest(point);
    }

    double distance(const Vec2d &point, int side = 0) const
    {
        if (packed.empty())
            return fallback.distance_from_lines<true>(point);
        const double d = packed.distance(point, side);
        if (!std::isnan(d))
            return d;
        return AABBTreeLines::point_outside_closed_contours(edges, AABBTreeLines::build_aabb_tree_over_indexed_lines(edges), point) * packed.nearest(point);
    }
};

}
