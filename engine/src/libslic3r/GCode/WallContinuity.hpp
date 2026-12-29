#ifndef slic3r_WallContinuity_hpp_
#define slic3r_WallContinuity_hpp_

#include "../Point.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace Slic3r {

struct LayerWalls
{
    static constexpr float unlimited = std::numeric_limits<float>::infinity();

    std::vector<size_t>  starts;
    std::vector<float>   limits;
    std::vector<Vec2f>   points;
    std::vector<int32_t> below;
    std::vector<int32_t> above;

    int add_wall()
    {
        starts.emplace_back(points.size());
        limits.emplace_back(unlimited);
        return int(starts.size()) - 1;
    }

    void add_line(const Vec2f &from, const Vec2f &to, float length)
    {
        const int steps = std::max(1, int(std::ceil(length)));
        for (int i = 0; i < steps; ++i)
            points.emplace_back(from + (to - from) * ((i + 0.5f) / steps));
    }

    void add_arc(const Vec2f &from, const Vec2f &center, float length, bool ccw)
    {
        const Vec2f arm   = from - center;
        const float angle = (ccw ? 1.f : -1.f) * length / std::max(arm.norm(), 1e-4f);
        const int   steps = std::max(1, int(std::ceil(length)));
        for (int i = 0; i < steps; ++i)
            points.emplace_back(center + Eigen::Rotation2Df(angle * (i + 0.5f) / steps) * arm);
    }

    static void stack(LayerWalls &lower, LayerWalls &upper)
    {
        lower.above = lower.touching(upper);
        upper.below = upper.touching(lower);
    }

    void release_points()
    {
        points.clear();
        points.shrink_to_fit();
    }

    bool follow(const std::vector<int32_t> &touching, const LayerWalls &other, float ratio)
    {
        bool               changed = false;
        std::vector<float> near_limits;
        for (size_t wall = 0; wall < starts.size(); ++wall) {
            const size_t begin = starts[wall];
            const size_t end   = wall + 1 < starts.size() ? starts[wall + 1] : touching.size();
            if (begin >= end)
                continue;
            near_limits.clear();
            for (size_t i = begin; i < end; ++i)
                near_limits.emplace_back(touching[i] < 0 ? unlimited : other.limits[touching[i]]);
            const auto middle = near_limits.begin() + (near_limits.size() - 1) / 2;
            std::nth_element(near_limits.begin(), middle, near_limits.end());
            if (*middle * ratio < limits[wall]) {
                limits[wall] = *middle * ratio;
                changed      = true;
            }
        }
        return changed;
    }

private:
    struct Grid
    {
        std::vector<uint64_t> used;
        std::vector<uint32_t> before;
        std::vector<uint32_t> starts;
        std::vector<uint32_t> cells;
        std::vector<Vec2f>    points;
        std::vector<int32_t>  walls;

        static uint32_t count_bits(uint64_t bits)
        {
            bits -= bits >> 1 & 0x5555555555555555ull;
            bits = (bits & 0x3333333333333333ull) + (bits >> 2 & 0x3333333333333333ull);
            return uint32_t(((bits + (bits >> 4)) & 0x0F0F0F0F0F0F0F0Full) * 0x0101010101010101ull >> 56);
        }
        uint32_t rank(size_t cell) const { return before[cell >> 6] + count_bits(used[cell >> 6] & ((uint64_t(1) << (cell & 63)) - 1)); }
        uint32_t three(size_t cell) const
        {
            const size_t word = cell >> 6, shift = cell & 63;
            return uint32_t(used[word] >> shift | (shift > 61 ? used[word + 1] << (64 - shift) : 0)) & 7;
        }
    };

    static constexpr float reach = 0.6f;

    static int cell(float v) { return int(std::floor(v / reach)); }

    std::vector<int32_t> touching(const LayerWalls &other) const
    {
        const size_t count = other.points.size();
        Vec2f        low = Vec2f::Constant(unlimited), high = Vec2f::Constant(-unlimited);
        for (const Vec2f &point : other.points) {
            low  = low.cwiseMin(point);
            high = high.cwiseMax(point);
        }
        constexpr float widest = 1e6f;
        if (count == 0)
            return std::vector<int32_t>(points.size(), -1);
        if (!(low.x() > -widest && low.y() > -widest && high.x() < widest && high.y() < widest))
            return this->touching_sparse(other);
        const int    first_x = cell(low.x()) - 2, first_y = cell(low.y()) - 2;
        const size_t columns = size_t(cell(high.x()) + 3 - first_x), rows = size_t(cell(high.y()) + 3 - first_y);
        if (columns * rows > (size_t(1) << 22) + 64 * count)
            return this->touching_sparse(other);

        thread_local Grid grid;
        grid.used.assign((columns * rows >> 6) + 2, 0);
        grid.before.resize(grid.used.size());
        grid.cells.resize(count);
        grid.points.resize(count);
        grid.walls.resize(count);
        for (size_t p = 0; p < count; ++p) {
            grid.cells[p] = uint32_t(size_t(cell(other.points[p].x()) - first_x) * rows + size_t(cell(other.points[p].y()) - first_y));
            grid.used[grid.cells[p] >> 6] |= uint64_t(1) << (grid.cells[p] & 63);
        }
        uint32_t total = 0;
        for (size_t word = 0; word < grid.used.size(); ++word) {
            grid.before[word] = total;
            total += Grid::count_bits(grid.used[word]);
        }
        grid.starts.assign(total + 1, 0);
        for (uint32_t &cell : grid.cells)
            ++grid.starts[cell = grid.rank(cell)];
        total = 0;
        for (uint32_t &start : grid.starts)
            start = total += start;
        for (size_t wall = 0; wall < other.starts.size(); ++wall)
            for (size_t p = other.starts[wall], end = wall + 1 < other.starts.size() ? other.starts[wall + 1] : count; p < end; ++p) {
                const uint32_t slot = --grid.starts[grid.cells[p]];
                grid.points[slot]   = other.points[p];
                grid.walls[slot]    = int32_t(wall);
            }

        std::vector<int32_t> out(points.size(), -1);
        for (size_t p = 0; p < points.size(); ++p) {
            const Vec2f &point = points[p];
            if (!(point.x() > low.x() - 2.f * reach && point.x() < high.x() + 2.f * reach && point.y() > low.y() - 2.f * reach && point.y() < high.y() + 2.f * reach))
                continue;
            const int x = cell(point.x()) - first_x, y = cell(point.y()) - first_y;
            if (x < 1 || y < 1 || x + 1 >= int(columns) || y + 1 >= int(rows))
                continue;
            float nearest = reach * reach;
            for (int column = x - 1; column <= x + 1; ++column) {
                const size_t   below = size_t(column) * rows + size_t(y - 1);
                const uint32_t used  = grid.three(below);
                if (used == 0)
                    continue;
                const uint32_t *start = grid.starts.data() + grid.rank(below);
                for (uint32_t q = start[0], end = start[(used & 1) + (used >> 1 & 1) + (used >> 2)]; q < end; ++q)
                    if (const float d = (grid.points[q] - point).squaredNorm(); d < nearest) {
                        nearest = d;
                        out[p]  = grid.walls[q];
                    }
            }
        }
        return out;
    }

    std::vector<int32_t> touching_sparse(const LayerWalls &other) const
    {
        static constexpr uint64_t empty = uint64_t(1) << 63;

        size_t size = 16;
        while (size < 2 * other.points.size())
            size *= 2;
        std::vector<uint64_t> keys(size, empty);
        std::vector<uint32_t> found(size);
        const auto slot = [&keys, size](int x, int y) {
            const uint64_t key = (uint64_t(uint32_t(x)) << 32) | uint32_t(y);
            size_t         i   = size_t((key * 0x9E3779B97F4A7C15ull) >> 32) & (size - 1);
            while (keys[i] != empty && keys[i] != key)
                i = (i + 1) & (size - 1);
            return std::make_pair(i, key);
        };
        std::vector<int32_t> next(other.points.size(), -1);
        for (size_t p = 0; p < other.points.size(); ++p) {
            const auto [i, key] = slot(cell(other.points[p].x()), cell(other.points[p].y()));
            if (keys[i] == key)
                next[p] = int32_t(found[i]);
            keys[i]  = key;
            found[i] = uint32_t(p);
        }

        std::vector<int32_t> out(points.size(), -1);
        for (size_t p = 0; p < points.size(); ++p) {
            const Vec2f &point   = points[p];
            const int    x       = cell(point.x()), y = cell(point.y());
            float        nearest = reach * reach;
            int32_t      hit     = -1;
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    if (const size_t i = slot(x + dx, y + dy).first; keys[i] != empty)
                        for (int32_t q = int32_t(found[i]); q >= 0; q = next[q])
                            if (const float d = (other.points[q] - point).squaredNorm(); d < nearest) {
                                nearest = d;
                                hit     = q;
                            }
            if (hit >= 0)
                out[p] = int32_t(std::upper_bound(other.starts.begin(), other.starts.end(), size_t(hit)) - other.starts.begin()) - 1;
        }
        return out;
    }
};

}

#endif
