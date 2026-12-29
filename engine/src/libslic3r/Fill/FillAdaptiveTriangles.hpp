#ifndef slic3r_FillAdaptiveTriangles_hpp_
#define slic3r_FillAdaptiveTriangles_hpp_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "FillBase.hpp"
#include "FillData.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polyline.hpp"

namespace Slic3r {

class PrintObject;

namespace FillAdaptiveTriangles {

class Field
{
public:
    Field(const PrintObject &object, size_t region_id, const Flow &flow, double angle, const std::function<void()> &throw_if_canceled);

    Polylines lines(double z, const ExPolygon &expolygon) const;

private:
    struct Level
    {
        double start;
        double offset;
    };

    double grown(const Level &level, double split) const;
    double split(size_t layer, int line, int column) const;

    std::vector<double>  m_z;
    std::vector<uint8_t> m_split;
    std::vector<Level>   m_levels;
    Point                m_center;
    double               m_angle{0.};
    double               m_cell{0.};
    double               m_width{0.};
    double               m_spacing{0.};
    double               m_step{0.};
    double               m_unit{0.};
    int                  m_first_line{0};
    int                  m_first_column{0};
    int                  m_lines{0};
    int                  m_columns{0};
};

class Filler : public Fill
{
public:
    Fill *clone() const override { return new Filler(*this); }
    bool  is_self_crossing() override { return false; }

    const Field *field{nullptr};

protected:
    void _fill_surface_single(const FillParams              &params,
                              unsigned int                   thickness_layers,
                              const std::pair<float, Point> &direction,
                              ExPolygon                      expolygon,
                              Polylines                     &polylines_out) override;
};

}
}

#endif
