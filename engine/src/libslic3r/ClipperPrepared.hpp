#ifndef slic3r_ClipperPrepared_hpp_
#define slic3r_ClipperPrepared_hpp_

#include <memory>

#include "ClipperUtils.hpp"

namespace Slic3r {

class PreparedClip
{
public:
    explicit PreparedClip(const Polygons &polygons);
    explicit PreparedClip(const ExPolygons &expolygons);
    ~PreparedClip();
    PreparedClip(PreparedClip &&) noexcept;
    PreparedClip &operator=(PreparedClip &&) noexcept;
    bool empty() const;

    struct Data;
    const Data &data() const { return *m_data; }

private:
    std::unique_ptr<Data> m_data;
};

ExPolygons intersection_ex(const Polygons &subject, const PreparedClip &clip);
ExPolygons intersection_ex(const ExPolygon &subject, const PreparedClip &clip);
ExPolygons intersection_ex(const ExPolygons &subject, const PreparedClip &clip);
ExPolygons diff_ex(const Polygons &subject, const PreparedClip &clip);
ExPolygons diff_ex(const ExPolygon &subject, const PreparedClip &clip);
ExPolygons diff_ex(const ExPolygons &subject, const PreparedClip &clip);
Polygons   intersection(const Polygons &subject, const PreparedClip &clip);
Polygons   intersection(const ExPolygons &subject, const PreparedClip &clip);
Polygons   diff(const Polygons &subject, const PreparedClip &clip);
Polygons   diff(const ExPolygons &subject, const PreparedClip &clip);
Polylines  intersection_pl(const Polylines &subject, const PreparedClip &clip);
Polylines  diff_pl(const Polylines &subject, const PreparedClip &clip);

}

#endif
