//Copyright (c) 2020 Ultimaker B.V.
//CuraEngine is released under the terms of the AGPLv3 or higher.


#ifndef UTILS_EXTRUSION_JUNCTION_H
#define UTILS_EXTRUSION_JUNCTION_H

#include "../../Point.hpp"
#include "libslic3r/libslic3r.h"
#include <cstddef>
#include <vector>

namespace Slic3r::Arachne
{

struct ExtrusionJunction
{
    Point p;

    coord_t w;

    size_t perimeter_index;

    ExtrusionJunction(const Point p, const coord_t w, const coord_t perimeter_index) : p(p), w(w), perimeter_index(perimeter_index) {}

    bool operator==(const ExtrusionJunction &other) const {
        return p == other.p && w == other.w && perimeter_index == other.perimeter_index;
    }

    coord_t x() const { return p.x(); }
    coord_t y() const { return p.y(); }
    coord_t z() const { return w; }
};

inline Point operator-(const ExtrusionJunction& a, const ExtrusionJunction& b)
{
    return a.p - b.p;
}

inline const Point& make_point(const ExtrusionJunction& ej)
{
    return ej.p;
}

using ExtrusionJunctions = std::vector<ExtrusionJunction>;

class LineJunctions
{
public:
    LineJunctions() = default;
    LineJunctions(const ExtrusionJunction *first, size_t count) : m_first(first), m_count(count) {}

    const ExtrusionJunction* begin() const { return m_first; }
    const ExtrusionJunction* end() const { return m_first + m_count; }
    size_t                   size() const { return m_count; }
    bool                     empty() const { return m_count == 0; }
    const ExtrusionJunction& front() const { return m_first[0]; }
    const ExtrusionJunction& operator[](size_t i) const { return m_first[i]; }

private:
    const ExtrusionJunction *m_first = nullptr;
    size_t                   m_count = 0;
};

struct StoredJunctions
{
    size_t count = 0;

    static size_t      bytes(size_t capacity) { return sizeof(StoredJunctions) + sizeof(ExtrusionJunction) * capacity; }
    ExtrusionJunction* items() { return reinterpret_cast<ExtrusionJunction*>(this + 1); }
    LineJunctions      view() { return { this->items(), count }; }
};

}
#endif
