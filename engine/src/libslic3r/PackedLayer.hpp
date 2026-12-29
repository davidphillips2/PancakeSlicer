#ifndef slic3r_PackedLayer_hpp_
#define slic3r_PackedLayer_hpp_

#include "BoundingBox.hpp"
#include "PackedBytes.hpp"

#include <array>
#include <mutex>

namespace Slic3r {

class Layer;

class PackedLayer
{
public:
    bool pack(const Layer &layer);
    void unpack_slices(Layer &layer) const;
    void unpack_walls(Layer &layer) const;
    void unpack_infill(Layer &layer) const;

    BoundingBox        extruded_box;
    size_t             slice_points{0};
    std::mutex         mutex;
    std::array<int, 3> loads{};

private:
    PackedBytes m_slices, m_walls, m_infill;
};

}

#endif
