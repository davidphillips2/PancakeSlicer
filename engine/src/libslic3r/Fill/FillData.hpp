#pragma once

#include "../DynamicPrintConfig.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <vector>

namespace Slic3r {

namespace FillAdaptive {

struct Octree;
struct OctreeDeleter { void operator()(Octree *p); };
using  OctreePtr = std::unique_ptr<Octree, OctreeDeleter>;

struct Octrees
{
    OctreePtr              object;
    std::vector<OctreePtr> bodies;

    Octree *get(int body) const
    {
        if (body >= 0 && size_t(body) < bodies.size() && bodies[body])
            return bodies[body].get();
        if (object)
            return object.get();
        for (const OctreePtr &octree : bodies)
            if (octree)
                return octree.get();
        return nullptr;
    }
};

struct RegionOctrees
{
    std::vector<Octrees> sets;
    std::vector<int>     region_set;

    const Octrees *region(size_t region_id) const
    {
        return region_id < region_set.size() && region_set[region_id] >= 0 ? &sets[region_set[region_id]] : nullptr;
    }
};

}

namespace FillLightning {

class Generator;
struct GeneratorDeleter { void operator()(Generator *p); };
using  GeneratorPtr = std::unique_ptr<Generator, GeneratorDeleter>;

}

namespace FillAdaptiveTriangles {

class Field;
using Fields = std::vector<std::unique_ptr<Field>>;

}

class TpmsRadialField;
class FlexField;
using TpmsRadialFieldPtr = std::unique_ptr<TpmsRadialField>;
using TpmsRadialFields = std::array<TpmsRadialFieldPtr, size_t(TpmsAdaptiveMode::Count)>;

}
