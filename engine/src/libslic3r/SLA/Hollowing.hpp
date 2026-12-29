#ifndef SLA_HOLLOWING_HPP
#define SLA_HOLLOWING_HPP

#include "libslic3r/Point.hpp"
#include <vector>

namespace Slic3r {

namespace sla {

struct DrainHole
{
    Vec3f pos;
    Vec3f normal;
    float radius;
    float height;
    bool  failed = false;

    DrainHole()
        : pos(Vec3f::Zero()), normal(Vec3f::UnitZ()), radius(5.f), height(10.f)
    {}

    DrainHole(Vec3f p, Vec3f n, float r, float h, bool fl = false)
        : pos(p), normal(n), radius(r), height(h), failed(fl)
    {}

    template<class Archive> inline void serialize(Archive &ar)
    {
        ar(pos, normal, radius, height, failed);
    }
};

using DrainHoles = std::vector<DrainHole>;

}
}

#endif
