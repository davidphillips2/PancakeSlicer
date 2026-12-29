#pragma once

#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Surface.hpp"

#include <cstdint>
#include <map>
#include <mutex>

namespace Slic3r {

struct ClipKey
{
    uint64_t a = 0x9e3779b97f4a7c15ull, b = 0xc2b2ae3d27d4eb4full;
    void add(uint64_t v)
    {
        a = (a ^ v) * 0xff51afd7ed558ccdull; a ^= a >> 32;
        b = (b + v) * 0xc4ceb9fe1a85ec53ull; b ^= b >> 29;
    }
    void add(const Polygon &polygon)
    {
        add(polygon.points.size());
        for (const Point &p : polygon.points) add(uint64_t(p.x())), add(uint64_t(p.y()));
    }
    void add(const ExPolygon &e)
    {
        add(e.holes.size());
        add(e.contour);
        for (const Polygon &hole : e.holes) add(hole);
    }
    void add(const Surfaces &surfaces)
    {
        add(surfaces.size());
        for (const Surface &s : surfaces) add(s.expolygon);
    }
    bool operator<(const ClipKey &rhs) const { return a < rhs.a || (a == rhs.a && b < rhs.b); }
};

template<class Make> ExPolygons remembered_clip(const ClipKey &key, Make &&make)
{
    constexpr size_t Budget = 4000000;
    static std::mutex                    mutex;
    static std::map<ClipKey, ExPolygons> kept;
    static size_t                        points = 0;
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (const auto it = kept.find(key); it != kept.end()) return it->second;
    }
    ExPolygons out = make();
    size_t     size = 8;
    for (const ExPolygon &e : out) size += e.holes.size() + count_points(e);
    const std::lock_guard<std::mutex> lock(mutex);
    if (points + size > Budget) kept.clear(), points = 0;
    if (kept.emplace(key, out).second) points += size;
    return out;
}

}
