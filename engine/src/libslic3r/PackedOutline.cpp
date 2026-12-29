#include "PackedOutline.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
#include "asm/Dispatch.hpp"
#endif

namespace Slic3r::AABBTreeLines {

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
using Segments = PackedOutline::Segments;
using Node = PackedOutline::Node;
static_assert(sizeof(Segments) == 256 && offsetof(Segments, by) == 192);
static_assert(sizeof(Node) == 320 && offsetof(Node, child) == 256);

extern "C" double pancake_seam_distance(const Segments *, const Node *, const Node *, double, double);
extern "C" double pancake_seam_nearest(const Segments *, const Node *, double, double);
extern "C" int pancake_seam_within(const Segments *, const Node *, double, double, double, double, double);

bool PackedOutline::enabled()
{
    static const bool enabled = avx512_enabled("PANCAKE_DISABLE_SEAMS_ASM");
    return enabled;
}

static void pad(Node &node, int count)
{
    for (int i = count; i < 8; ++i) {
        node.low_x[i] = std::numeric_limits<double>::infinity();
        node.high_x[i] = -node.low_x[i];
        node.low_y[i] = node.high_y[i] = 0.;
    }
}

int32_t PackedOutline::branch(Bounds *first, Bounds *last)
{
    const int32_t index = int32_t(nodes.size());
    nodes.emplace_back();
    const size_t count = last - first;
    size_t step = 1;
    while (step * 8 < count)
        step *= 8;
    int lane = 0;
    for (Bounds *begin = first; begin < last; ++lane) {
        Bounds *end = begin + std::min<size_t>(step, last - begin);
        Bounds box = *begin;
        for (Bounds *p = begin + 1; p < end; ++p)
            for (int axis = 0; axis < 2; ++axis) {
                box.low[axis] = std::min(box.low[axis], p->low[axis]);
                box.high[axis] = std::max(box.high[axis], p->high[axis]);
            }
        Node &node = nodes[index];
        node.low_x[lane] = box.low[0];
        node.high_x[lane] = box.high[0];
        node.low_y[lane] = box.low[1];
        node.high_y[lane] = box.high[1];
        const int32_t child = end - begin == 1 ? ~box.index : branch(begin, end);
        nodes[index].child[lane] = child;
        begin = end;
    }
    pad(nodes[index], lane);
    return index;
}

size_t PackedOutline::band(double y) const
{
    return size_t(std::clamp((y - bottom) * scale, 0., double(offsets.size() - 2)));
}

bool PackedOutline::build(const Linesf &lines, bool gaps)
{
    if (!enabled() || lines.empty() || lines.size() > size_t(INT32_MAX))
        return false;
    std::vector<Bounds> bounds;
    bounds.reserve((lines.size() + 7) / 8);
    segments.reserve(bounds.capacity());
    bottom = lines.front().a.y();
    double top = bottom;
    for (size_t first = 0; first < lines.size();) {
        size_t end = first + 1;
        while (end < lines.size() && end < first + 8 && lines[end - 1].b == lines[end].a)
            ++end;
        Vec2d a = lines[first].a, low = a, high = a;
        Segments &s = segments.emplace_back();
        for (size_t i = 0; i < 8; ++i) {
            const Vec2d &b = lines[std::min(first + i, end - 1)].b;
            s.ax[i] = a.x();
            s.ay[i] = a.y();
            s.bx[i] = b.x();
            s.by[i] = b.y();
            low = low.cwiseMin(b);
            high = high.cwiseMax(b);
            a = b;
        }
        bottom = std::min(bottom, low.y());
        top = std::max(top, high.y());
        bounds.push_back({{low.x(), low.y()}, {high.x(), high.y()}, int32_t(bounds.size())});
        first = end;
    }
    if (!gaps) {
        scale = std::min(1., std::min(255., double(bounds.size())) / std::max(top - bottom, 1.));
        offsets.resize(2 + size_t((top - bottom) * scale));
        std::vector<size_t> counts(offsets.size() - 1);
        size_t total = 0;
        for (const Bounds &b : bounds) {
            const size_t first = band(b.low[1] - 1.), last = band(b.high[1] + 1.);
            total += last - first + 1;
            if (total > 32 * bounds.size()) {
                segments.clear();
                offsets.clear();
                return false;
            }
            for (size_t j = first; j <= last; ++j)
                ++counts[j];
        }
        for (size_t j = 0; j < counts.size(); ++j)
            offsets[j + 1] = offsets[j] + (counts[j] + 7) / 8;
        slabs.resize(offsets.back());
        for (size_t j = 0; j < counts.size(); ++j)
            if (counts[j] % 8)
                pad(slabs[offsets[j + 1] - 1], int(counts[j] % 8));
        for (const Bounds &b : bounds) {
            const size_t last = band(b.high[1] + 1.);
            for (size_t j = band(b.low[1] - 1.); j <= last; ++j) {
                const size_t pos = --counts[j], lane = pos % 8;
                Node &slab = slabs[offsets[j] + pos / 8];
                slab.low_x[lane] = b.low[0];
                slab.high_x[lane] = b.high[0];
                slab.low_y[lane] = segments[b.index].ay[0];
                slab.high_y[lane] = segments[b.index].by[7];
                slab.child[lane] = b.index;
            }
        }
    }
    nodes.reserve(bounds.size() / 7 + 4);
    branch(bounds.data(), bounds.data() + bounds.size());
    return true;
}

int PackedOutline::faces_wall(const Vec2d &point, double half_width, double inset) const
{
    const double radius = 0.7 + half_width + inset;
    return pancake_seam_within(segments.data(), nodes.data(), point.x(), point.y(), radius * radius,
                               1.5 * half_width + inset, half_width + inset + 0.05);
}

double PackedOutline::nearest(const Vec2d &point) const
{
    return pancake_seam_nearest(segments.data(), nodes.data(), point.x(), point.y());
}

double PackedOutline::distance(const Vec2d &point, int side) const
{
    const size_t j = band(point.y());
    const double d = offsets[j] == offsets[j + 1] ? 1. :
        pancake_seam_distance(segments.data(), slabs.data() + offsets[j], slabs.data() + offsets[j + 1], point.x(), point.y());
    if (std::abs(d) < 1. || d == -side || std::isnan(d))
        return d;
    return std::copysign(nearest(point), d);
}
#else
bool PackedOutline::enabled() { return false; }
bool PackedOutline::build(const Linesf &, bool) { return false; }
int PackedOutline::faces_wall(const Vec2d &, double, double) const { return -1; }
double PackedOutline::nearest(const Vec2d &) const { return std::numeric_limits<double>::infinity(); }
double PackedOutline::distance(const Vec2d &, int) const { return std::numeric_limits<double>::quiet_NaN(); }
#endif

}
