#include <CGAL/Simple_cartesian.h>
#include <CGAL/Interval_nt.h>
#include <CGAL/Cartesian_converter.h>
#include <CGAL/Filtered_kernel.h>
#include <CGAL/Kernel/Type_equality_wrapper.h>
#include <CGAL/Filtered_predicate.h>
#include <CGAL/enum.h>
#include <CGAL/Kernel/global_functions_2.h>
#include <boost/next_prior.hpp>
#include <boost/container/small_vector.hpp>
#include <CGAL/Exact_predicates_exact_constructions_kernel.h>
#include <CGAL/Arr_segment_traits_2.h>
#include <CGAL/Surface_sweep_2_algorithms.h>
#include <boost/variant/get.hpp>
#include <iterator>
#include <limits>
#include <vector>
#include <cassert>

#include "libslic3r/Geometry/Voronoi.hpp"
#include "libslic3r/Geometry/VoronoiUtils.hpp"
#include "libslic3r/Arachne/utils/PolygonsSegmentIndex.hpp"
#include "libslic3r/MultiMaterialSegmentation.hpp"
#include "VoronoiUtilsCgal.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Point.hpp"

namespace CGAL {
class MP_Float;
}

using VD = Slic3r::Geometry::VoronoiDiagram;

namespace Slic3r::Geometry {

using PolygonsSegmentIndexConstIt = std::vector<Arachne::PolygonsSegmentIndex>::const_iterator;
using LinesIt                     = Lines::iterator;
using ColoredLinesConstIt         = ColoredLines::const_iterator;

template bool VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(const VD &, LinesIt, LinesIt);
template bool VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(const VD &, VD::SegmentIt, VD::SegmentIt);
template bool VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(const VD &, ColoredLinesConstIt, ColoredLinesConstIt);
template bool VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(const VD &, PolygonsSegmentIndexConstIt, PolygonsSegmentIndexConstIt);

namespace impl {
    using K   = CGAL::Simple_cartesian<double>;
    using FK  = CGAL::Simple_cartesian<CGAL::Interval_nt_advanced>;
    using EK  = CGAL::Simple_cartesian<CGAL::MP_Float>;
    using C2E = CGAL::Cartesian_converter<K, EK>;
    using C2F = CGAL::Cartesian_converter<K, FK>;
    class Epick : public CGAL::Filtered_kernel_adaptor<CGAL::Type_equality_wrapper<K::Base<Epick>::Type, Epick>, true> {};

    template<typename K>
    inline typename K::Vector_2 calculate_parabolic_tangent_vector(
        const typename K::Point_2 &p,
        const typename K::Point_2 &f,
        const typename K::Point_2 &u,
        const typename K::Point_2 &v,
        const typename K::Orientation &tangent_orientation)
    {
        using RT       = typename K::RT;
        using Vector_2 = typename K::Vector_2;

        const Vector_2 directrix_vec            = v - u;
        const RT       directrix_vec_sqr_length = CGAL::scalar_product(directrix_vec, directrix_vec);
        Vector_2       focus_vec                = (f - u) * directrix_vec_sqr_length - directrix_vec * CGAL::scalar_product(directrix_vec, p - u);
        Vector_2       tangent_vec              = focus_vec.perpendicular(tangent_orientation);
        return tangent_vec;
    }

    template<typename K> struct ParabolicTangentToSegmentOrientationPredicate
    {
        using Point_2     = typename K::Point_2;
        using Vector_2    = typename K::Vector_2;
        using Orientation = typename K::Orientation;
        using result_type = typename K::Orientation;

        result_type operator()(
            const Point_2 &p,
            const Point_2 &q,
            const Point_2 &f,
            const Point_2 &u,
            const Point_2 &v,
            const Orientation &tangent_orientation) const
        {
            assert(tangent_orientation == CGAL::Orientation::LEFT_TURN || tangent_orientation == CGAL::Orientation::RIGHT_TURN);

            Vector_2 tangent_vec = calculate_parabolic_tangent_vector<K>(p, f, u, v, tangent_orientation);
            Vector_2 linear_vec  = q - p;

            return CGAL::sign(tangent_vec.x() * linear_vec.y() - tangent_vec.y() * linear_vec.x());
        }
    };

    template<typename K> struct ParabolicTangentToParabolicTangentOrientationPredicate
    {
        using Point_2     = typename K::Point_2;
        using Vector_2    = typename K::Vector_2;
        using Orientation = typename K::Orientation;
        using result_type = typename K::Orientation;

        result_type operator()(
            const Point_2 &p,
            const Point_2 &f_0,
            const Point_2 &u_0,
            const Point_2 &v_0,
            const Orientation &tangent_orientation_0,
            const Point_2 &f_1,
            const Point_2 &u_1,
            const Point_2 &v_1,
            const Orientation &tangent_orientation_1) const
        {
            assert(tangent_orientation_0 == CGAL::Orientation::LEFT_TURN || tangent_orientation_0 == CGAL::Orientation::RIGHT_TURN);
            assert(tangent_orientation_1 == CGAL::Orientation::LEFT_TURN || tangent_orientation_1 == CGAL::Orientation::RIGHT_TURN);

            Vector_2 tangent_vec_0 = calculate_parabolic_tangent_vector<K>(p, f_0, u_0, v_0, tangent_orientation_0);
            Vector_2 tangent_vec_1 = calculate_parabolic_tangent_vector<K>(p, f_1, u_1, v_1, tangent_orientation_1);

            return CGAL::sign(tangent_vec_0.x() * tangent_vec_1.y() - tangent_vec_0.y() * tangent_vec_1.x());
        }
    };

    using ParabolicTangentToSegmentOrientationPredicateFiltered = CGAL::Filtered_predicate<ParabolicTangentToSegmentOrientationPredicate<EK>, ParabolicTangentToSegmentOrientationPredicate<FK>, C2E, C2F>;
    using ParabolicTangentToParabolicTangentOrientationPredicateFiltered = CGAL::Filtered_predicate<ParabolicTangentToParabolicTangentOrientationPredicate<EK>, ParabolicTangentToParabolicTangentOrientationPredicate<FK>, C2E, C2F>;
}

using ParabolicTangentToSegmentOrientation = impl::ParabolicTangentToSegmentOrientationPredicateFiltered;
using ParabolicTangentToParabolicTangentOrientation = impl::ParabolicTangentToParabolicTangentOrientationPredicateFiltered;
using CGAL_Point   = impl::K::Point_2;

inline CGAL_Point to_cgal_point(const VD::vertex_type *pt) { return {pt->x(), pt->y()}; }
inline CGAL_Point to_cgal_point(const Point &pt) { return {pt.x(), pt.y()}; }
inline CGAL_Point to_cgal_point(const Vec2d &pt) { return {pt.x(), pt.y()}; }

inline Linef make_linef(const VD::edge_type &edge)
{
    const VD::vertex_type *v0 = edge.vertex0();
    const VD::vertex_type *v1 = edge.vertex1();
    return {Vec2d(v0->x(), v0->y()), Vec2d(v1->x(), v1->y())};
}

constexpr double turn_tolerance = 4e-15;

inline CGAL::Orientation known_turn(double turn, double magnitude)
{
    const double limit = turn_tolerance * magnitude;
    return turn > limit ? CGAL::Orientation::LEFT_TURN : turn < -limit ? CGAL::Orientation::RIGHT_TURN : CGAL::Orientation::COLLINEAR;
}

inline CGAL::Orientation turn_of(const CGAL_Point &a, const CGAL_Point &b, const CGAL_Point &c)
{
    const double left = (b.x() - a.x()) * (c.y() - a.y()), right = (b.y() - a.y()) * (c.x() - a.x());
    if (const CGAL::Orientation known = known_turn(left - right, std::abs(left) + std::abs(right)); known != CGAL::Orientation::COLLINEAR)
        return known;
    return CGAL::orientation(a, b, c);
}

[[maybe_unused]] inline bool is_equal(const VD::vertex_type &vertex_first, const VD::vertex_type &vertex_second) { return vertex_first.x() == vertex_second.x() && vertex_first.y() == vertex_second.y(); }

bool VoronoiUtilsCgal::is_voronoi_diagram_planar_intersection(const VD &voronoi_diagram)
{
    using CGAL_E_Point   = CGAL::Exact_predicates_exact_constructions_kernel::Point_2;
    using CGAL_E_Segment = CGAL::Arr_segment_traits_2<CGAL::Exact_predicates_exact_constructions_kernel>::Curve_2;
    auto to_cgal_point   = [](const VD::vertex_type &pt) -> CGAL_E_Point { return {pt.x(), pt.y()}; };

    assert(std::all_of(voronoi_diagram.edges().cbegin(), voronoi_diagram.edges().cend(),
                       [](const VD::edge_type &edge) { return edge.color() == 0; }));

    std::vector<CGAL_E_Segment> segments;
    segments.reserve(voronoi_diagram.num_edges());

    for (const VD::edge_type &edge : voronoi_diagram.edges()) {
        if (edge.color() != 0)
            continue;

        if (edge.is_finite() && edge.is_linear() && edge.vertex0() != nullptr && edge.vertex1() != nullptr &&
            VoronoiUtils::is_finite(*edge.vertex0()) && VoronoiUtils::is_finite(*edge.vertex1())) {
            segments.emplace_back(to_cgal_point(*edge.vertex0()), to_cgal_point(*edge.vertex1()));
            edge.color(1);
            assert(edge.twin() != nullptr);
            edge.twin()->color(1);
        }
    }

    for (const VD::edge_type &edge : voronoi_diagram.edges())
        edge.color(0);

    std::vector<CGAL_E_Point> intersections_pt;
    CGAL::compute_intersection_points(segments.begin(), segments.end(), std::back_inserter(intersections_pt));
    return intersections_pt.empty();
}

struct ParabolicSegment
{
    const Point focus;
    const Line  directrix;
    const Linef segment;
    const CGAL::Orientation is_focus_on_left;
};

template<typename SegmentIterator>
inline static typename boost::polygon::enable_if<
    typename boost::polygon::gtl_if<typename boost::polygon::is_segment_concept<
        typename boost::polygon::geometry_concept<typename std::iterator_traits<SegmentIterator>::value_type>::type>::type>::type,
    ParabolicSegment>::type
get_parabolic_segment(const VD::edge_type &edge, const SegmentIterator segment_begin, const SegmentIterator segment_end)
{
    using Segment = typename std::iterator_traits<SegmentIterator>::value_type;
    assert(edge.is_curved());

    const VD::cell_type *left_cell  = edge.cell();
    const VD::cell_type *right_cell = edge.twin()->cell();

    const Point       focus_pt   = VoronoiUtils::get_source_point(*(left_cell->contains_point() ? left_cell : right_cell), segment_begin, segment_end);
    const Segment    &directrix  = VoronoiUtils::get_source_segment(*(left_cell->contains_point() ? right_cell : left_cell), segment_begin, segment_end);
    CGAL::Orientation focus_side = CGAL::opposite(turn_of(to_cgal_point(edge.vertex0()), to_cgal_point(edge.vertex1()), to_cgal_point(focus_pt)));

    assert(focus_side == CGAL::Orientation::LEFT_TURN || focus_side == CGAL::Orientation::RIGHT_TURN);

    const Point directrix_from = boost::polygon::segment_traits<Segment>::get(directrix, boost::polygon::LOW);
    const Point directrix_to   = boost::polygon::segment_traits<Segment>::get(directrix, boost::polygon::HIGH);
    return {focus_pt, Line(directrix_from, directrix_to), make_linef(edge), focus_side};
}

struct BoundedVector
{
    Vec2d value;
    Vec2d magnitude;
};

inline BoundedVector parabola_tangent(const ParabolicSegment &parabola)
{
    constexpr int64_t limit     = int64_t(1) << 31;
    const Vec2i64     directrix = (parabola.directrix.b - parabola.directrix.a).cast<int64_t>(), to_focus = (parabola.focus - parabola.directrix.a).cast<int64_t>();
    if (std::max(directrix.cwiseAbs().maxCoeff(), to_focus.cwiseAbs().maxCoeff()) >= limit) {
        const double unbounded = std::numeric_limits<double>::infinity();
        return { Vec2d::Zero(), { unbounded, unbounded } };
    }
    const double height    = double(directrix.x() * to_focus.y() - directrix.y() * to_focus.x());
    const Vec2d  direction = directrix.cast<double>(), from_focus = parabola.segment.a - parabola.focus.cast<double>();
    const double along     = direction.dot(from_focus), most_along = direction.cwiseAbs().dot(from_focus.cwiseAbs());
    const Vec2d  tangent   = height * direction + along * Vec2d(-direction.y(), direction.x());
    const Vec2d  magnitude = std::abs(height) * direction.cwiseAbs() + most_along * Vec2d(std::abs(direction.y()), std::abs(direction.x()));
    return { parabola.is_focus_on_left == CGAL::Orientation::LEFT_TURN ? Vec2d(-tangent) : tangent, magnitude };
}

inline CGAL::Orientation known_turn(const BoundedVector &a, const BoundedVector &b)
{
    return known_turn(a.value.x() * b.value.y() - a.value.y() * b.value.x(), a.magnitude.x() * b.magnitude.y() + a.magnitude.y() * b.magnitude.x());
}

template<typename SegmentIterator>
inline static typename boost::polygon::enable_if<
    typename boost::polygon::gtl_if<typename boost::polygon::is_segment_concept<
        typename boost::polygon::geometry_concept<typename std::iterator_traits<SegmentIterator>::value_type>::type>::type>::type,
    CGAL::Orientation>::type
orientation_of_two_edges(const VD::edge_type &edge_a, const VD::edge_type &edge_b, const SegmentIterator segment_begin, const SegmentIterator segment_end)
{
    assert(is_equal(*edge_a.vertex0(), *edge_b.vertex0()));
    CGAL::Orientation orientation;
    if (edge_a.is_linear() && edge_b.is_linear()) {
        orientation = turn_of(to_cgal_point(edge_a.vertex0()), to_cgal_point(edge_a.vertex1()), to_cgal_point(edge_b.vertex1()));
    } else if (edge_a.is_curved() && edge_b.is_curved()) {
        const ParabolicSegment parabolic_a = get_parabolic_segment(edge_a, segment_begin, segment_end);
        const ParabolicSegment parabolic_b = get_parabolic_segment(edge_b, segment_begin, segment_end);
        if (const CGAL::Orientation known = known_turn(parabola_tangent(parabolic_a), parabola_tangent(parabolic_b)); known != CGAL::Orientation::COLLINEAR)
            return known;
        orientation = ParabolicTangentToParabolicTangentOrientation{}(to_cgal_point(parabolic_a.segment.a),
                                                                      to_cgal_point(parabolic_a.focus),
                                                                      to_cgal_point(parabolic_a.directrix.a),
                                                                      to_cgal_point(parabolic_a.directrix.b),
                                                                      parabolic_a.is_focus_on_left,
                                                                      to_cgal_point(parabolic_b.focus),
                                                                      to_cgal_point(parabolic_b.directrix.a),
                                                                      to_cgal_point(parabolic_b.directrix.b),
                                                                      parabolic_b.is_focus_on_left);
        return orientation;
    } else {
        assert(edge_a.is_curved() != edge_b.is_curved());

        const VD::edge_type   &linear_edge    = edge_a.is_curved() ? edge_b : edge_a;
        const VD::edge_type   &parabolic_edge = edge_a.is_curved() ? edge_a : edge_b;
        const ParabolicSegment parabolic      = get_parabolic_segment(parabolic_edge, segment_begin, segment_end);
        const Vec2d            along(linear_edge.vertex1()->x() - parabolic.segment.a.x(), linear_edge.vertex1()->y() - parabolic.segment.a.y());
        orientation = known_turn(parabola_tangent(parabolic), { along, along.cwiseAbs() });
        if (orientation == CGAL::Orientation::COLLINEAR)
            orientation = ParabolicTangentToSegmentOrientation{}(to_cgal_point(parabolic.segment.a), to_cgal_point(linear_edge.vertex1()),
                                                                 to_cgal_point(parabolic.focus),
                                                                 to_cgal_point(parabolic.directrix.a),
                                                                 to_cgal_point(parabolic.directrix.b),
                                                                 parabolic.is_focus_on_left);

        if (edge_b.is_curved())
            orientation = CGAL::opposite(orientation);
    }

    return orientation;
}

template<typename SegmentIterator> class EdgeFan
{
public:
    EdgeFan(const SegmentIterator segment_begin, const SegmentIterator segment_end) : m_segment_begin(segment_begin), m_segment_end(segment_end) {}

    void clear() { m_spokes.clear(); }
    size_t size() const { return m_spokes.size(); }

    void add(const VD::edge_type &edge) { m_spokes.push_back({ &edge, {} }); }

    void find_tangents()
    {
        for (Spoke &spoke : m_spokes)
            if (const VD::edge_type &edge = *spoke.edge; edge.is_curved())
                spoke.tangent = parabola_tangent(get_parabolic_segment(edge, m_segment_begin, m_segment_end));
            else {
                const Vec2d along(edge.vertex1()->x() - edge.vertex0()->x(), edge.vertex1()->y() - edge.vertex0()->y());
                spoke.tangent = { along, along.cwiseAbs() };
            }
    }

    bool are_ccw(size_t first, size_t second, size_t third) const
    {
        using CGAL::Orientation;
        const Orientation unknown = Orientation::COLLINEAR;
        Orientation       a = this->estimate(first, second), b = this->estimate(first, third), c = this->estimate(second, third);
        if (a == unknown) {
            if (b == Orientation::RIGHT_TURN)
                return true;
            a = this->exact(first, second);
            if (a == Orientation::COLLINEAR)
                return (b == unknown ? this->exact(first, third) : b) == Orientation::RIGHT_TURN;
        }
        if (a == Orientation::LEFT_TURN) {
            if (b == Orientation::RIGHT_TURN || c == Orientation::LEFT_TURN)
                return true;
            return (b == unknown ? this->exact(first, third) : b) != Orientation::LEFT_TURN || (c == unknown ? this->exact(second, third) : c) != Orientation::RIGHT_TURN;
        }
        if (b == Orientation::RIGHT_TURN || c == Orientation::LEFT_TURN)
            return true;
        return (b == unknown ? this->exact(first, third) : b) == Orientation::RIGHT_TURN || (c == unknown ? this->exact(second, third) : c) == Orientation::LEFT_TURN;
    }

private:
    struct Spoke
    {
        const VD::edge_type *edge;
        BoundedVector        tangent;
    };

    CGAL::Orientation estimate(size_t a, size_t b) const { return known_turn(m_spokes[a].tangent, m_spokes[b].tangent); }
    CGAL::Orientation exact(size_t a, size_t b) const { return orientation_of_two_edges(*m_spokes[a].edge, *m_spokes[b].edge, m_segment_begin, m_segment_end); }

    const SegmentIterator                     m_segment_begin, m_segment_end;
    boost::container::small_vector<Spoke, 8> m_spokes;
};

template<typename SegmentIterator>
typename boost::polygon::enable_if<
    typename boost::polygon::gtl_if<typename boost::polygon::is_segment_concept<
        typename boost::polygon::geometry_concept<typename std::iterator_traits<SegmentIterator>::value_type>::type>::type>::type,
    bool>::type
VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(const VD             &voronoi_diagram,
                                                  const SegmentIterator segment_begin,
                                                  const SegmentIterator segment_end)
{
    EdgeFan<SegmentIterator> fan(segment_begin, segment_end);
    for (const VD::vertex_type &vertex : voronoi_diagram.vertices()) {
        if (!VoronoiUtils::is_finite(vertex))
            continue;
        fan.clear();
        const VD::edge_type *edge = vertex.incident_edge();
        do {
            if (edge->is_finite() && VoronoiUtils::is_finite(*edge->vertex1()))
                fan.add(*edge);
            edge = edge->rot_next();
        } while (edge != vertex.incident_edge());

        const size_t count = fan.size();
        if (count <= 2)
            continue;
        fan.find_tangents();
        for (size_t i = 0; i < count; ++i)
            if (!fan.are_ccw(i == 0 ? count - 1 : i - 1, i, i + 1 == count ? 0 : i + 1))
                return false;
    }

    return true;
}

}
