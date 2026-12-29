#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cassert>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <unordered_map>

#include "ClipperUtils.hpp"
#include "ClipperPrepared.hpp"
#include "AABBTreeIndirect.hpp"
#include "BoundingBox.hpp"
#include "Exception.hpp"
#include "ExPolygon.hpp"
#include "Point.hpp"
#include "Polygon.hpp"
#include "Polyline.hpp"
#include "Line.hpp"
#include "ShortestPath.hpp"
#include "libslic3r.h"
#include "Surface.hpp"

#include <clipper2/clipper.h>
#include <utility>
#include <vector>
#include "ExtrusionEntity.hpp"

#ifdef CLIPPER_UTILS_DEBUG
#include "SVG.hpp"
#endif
#if defined(SLIC3R_PROFILE) && defined(CLIPPER_UTILS_PROFILE)
	#include <Shiny/Shiny.h>
	#define CLIPPERUTILS_PROFILE_FUNC() PROFILE_FUNC()
	#define CLIPPERUTILS_PROFILE_BLOCK(name) PROFILE_BLOCK(name)
#else
	#define CLIPPERUTILS_PROFILE_FUNC()
	#define CLIPPERUTILS_PROFILE_BLOCK(name)
#endif

namespace Slic3r {

namespace ClipperUtils {
Points EmptyPathsProvider::s_empty_points;
Points SinglePathProvider::s_end;

template<typename PointsType> inline void clip_clipper_polygon_with_subject_bbox_templ(const PointsType &src, const BoundingBox &bbox, PointsType &out, const bool get_entire_polygons=false)
{
    using PointType = typename PointsType::value_type;

    out.clear();
    const size_t cnt = src.size();
    if (cnt < 3) return;

    enum class Side { Left = 1, Right = 2, Top = 4, Bottom = 8 };

    auto sides = [&bbox](const PointType &p) {
        return int(p.x() < bbox.min.x()) * int(Side::Left) + int(p.x() > bbox.max.x()) * int(Side::Right) + int(p.y() < bbox.min.y()) * int(Side::Bottom) +
               int(p.y() > bbox.max.y()) * int(Side::Top);
    };

    int          sides_prev = sides(src.back());
    int          sides_this = sides(src.front());
    const size_t last       = cnt - 1;
    if (get_entire_polygons) {
        for (size_t i = 0; i < last; ++i) {
            if (const int common = sides_prev & sides_this; common != 0) {
                size_t next = i + 1;
                if (common & int(Side::Left))
                    while (next <= last && src[next].x() < bbox.min.x()) ++next;
                else if (common & int(Side::Right))
                    while (next <= last && src[next].x() > bbox.max.x()) ++next;
                else if (common & int(Side::Bottom))
                    while (next <= last && src[next].y() < bbox.min.y()) ++next;
                else
                    while (next <= last && src[next].y() > bbox.max.y()) ++next;
                if (next > i + 1) {
                    i          = next - 1;
                    sides_this = sides(src[i]);
                    if (i == last)
                        break;
                }
            }
            int sides_next = sides(src[i + 1]);
            if (sides_this == 0 || (sides_prev & sides_this & sides_next) == 0) {
                out = src;
                return;
            }
            sides_this = sides_next;
        }
        return;
    }
    for (size_t i = 0; i < last; ++i) {
        if (const int common = sides_prev & sides_this; common != 0) {
            size_t next = i + 1;
            if (common & int(Side::Left))
                while (next <= last && src[next].x() < bbox.min.x()) ++next;
            else if (common & int(Side::Right))
                while (next <= last && src[next].x() > bbox.max.x()) ++next;
            else if (common & int(Side::Bottom))
                while (next <= last && src[next].y() < bbox.min.y()) ++next;
            else
                while (next <= last && src[next].y() > bbox.max.y()) ++next;
            if (next > i + 1) {
                i          = next - 1;
                sides_this = sides(src[i]);
                if (i == last)
                    break;
            }
        }
        int sides_next = sides(src[i + 1]);
        if (sides_this == 0 || (sides_prev & sides_this & sides_next) == 0) {
            if (out.empty())
                out.reserve(cnt);
            out.emplace_back(src[i]);
            sides_prev = sides_this;
        }
        sides_this = sides_next;
    }

    if (!out.empty()) {
        if (int sides_next = sides(out.front());
            sides_this == 0 || (sides_prev & sides_this & sides_next) == 0)
            out.emplace_back(src.back());
    }
}

void clip_clipper_polygon_with_subject_bbox(const Points &src, const BoundingBox &bbox, Points &out, const bool get_entire_polygons) { clip_clipper_polygon_with_subject_bbox_templ(src, bbox, out, get_entire_polygons); }
void clip_clipper_polygon_with_subject_bbox(const ZPoints &src, const BoundingBox &bbox, ZPoints &out) { clip_clipper_polygon_with_subject_bbox_templ(src, bbox, out); }

template<typename PointsType> [[nodiscard]] PointsType clip_clipper_polygon_with_subject_bbox_templ(const PointsType &src, const BoundingBox &bbox)
{
    PointsType out;
    clip_clipper_polygon_with_subject_bbox(src, bbox, out);
    return out;
}

[[nodiscard]] Points  clip_clipper_polygon_with_subject_bbox(const Points &src, const BoundingBox &bbox) { return clip_clipper_polygon_with_subject_bbox_templ(src, bbox); }
[[nodiscard]] ZPoints clip_clipper_polygon_with_subject_bbox(const ZPoints &src, const BoundingBox &bbox) { return clip_clipper_polygon_with_subject_bbox_templ(src, bbox); }

void clip_clipper_polygon_with_subject_bbox(const Polygon &src, const BoundingBox &bbox, Polygon &out) { 
    clip_clipper_polygon_with_subject_bbox(src.points, bbox, out.points);
}

[[nodiscard]] Polygon clip_clipper_polygon_with_subject_bbox(const Polygon &src, const BoundingBox &bbox, const bool get_entire_polygons)
{
    Polygon out;
    clip_clipper_polygon_with_subject_bbox(src.points, bbox, out.points, get_entire_polygons);
    return out;
}

[[nodiscard]] Polygons clip_clipper_polygons_with_subject_bbox(const Polygons &src, const BoundingBox &bbox)
{
    Polygons out;
    out.reserve(src.size());
    Polygon tmp;
    for (const Polygon &p : src) {
        clip_clipper_polygon_with_subject_bbox(p, bbox, tmp);
        if (!tmp.empty())
            out.emplace_back(std::move(tmp));
    }
    return out;
}
[[nodiscard]] Polygons clip_clipper_polygons_with_subject_bbox(const ExPolygon &src, const BoundingBox &bbox, const bool get_entire_polygons)
{
    Polygons out;
    out.reserve(src.num_contours());
    Polygon tmp;
    clip_clipper_polygon_with_subject_bbox(src.contour.points, bbox, tmp.points, get_entire_polygons);
    if (!tmp.empty())
        out.emplace_back(std::move(tmp));
    for (const Polygon &p : src.holes) {
        clip_clipper_polygon_with_subject_bbox(p.points, bbox, tmp.points, get_entire_polygons);
        if (!tmp.empty())
            out.emplace_back(std::move(tmp));
    }
    return out;
}
[[nodiscard]] Polygons clip_clipper_polygons_with_subject_bbox(const ExPolygons &src, const BoundingBox &bbox, const bool get_entire_polygons)
{
    Polygons out;
    out.reserve(number_polygons(src));
    Polygon tmp;
    for (const ExPolygon &ep : src) {
        clip_clipper_polygon_with_subject_bbox(ep.contour.points, bbox, tmp.points, get_entire_polygons);
        if (!tmp.empty())
            out.emplace_back(std::move(tmp));
        for (const Polygon &p : ep.holes) {
            clip_clipper_polygon_with_subject_bbox(p.points, bbox, tmp.points, get_entire_polygons);
            if (!tmp.empty())
                out.emplace_back(std::move(tmp));
        }
    }
    return out;
}
}

namespace C2 = Clipper2Lib;

namespace {

C2::ClipType to_c2(ClipType type)
{
    switch (type) {
    case ctIntersection: return C2::ClipType::Intersection;
    case ctUnion:        return C2::ClipType::Union;
    case ctDifference:   return C2::ClipType::Difference;
    default:                         return C2::ClipType::Xor;
    }
}

C2::FillRule to_c2(PolyFillType type)
{
    switch (type) {
    case pftEvenOdd:  return C2::FillRule::EvenOdd;
    case pftNonZero:  return C2::FillRule::NonZero;
    case pftPositive: return C2::FillRule::Positive;
    default:                      return C2::FillRule::Negative;
    }
}

C2::JoinType to_c2(JoinType type)
{
    switch (type) {
    case jtSquare: return C2::JoinType::Square;
    case jtRound:  return C2::JoinType::Round;
    default:                   return C2::JoinType::Miter;
    }
}

C2::EndType to_c2(EndType type)
{
    switch (type) {
    case etClosedPolygon: return C2::EndType::Polygon;
    case etClosedLine:    return C2::EndType::Joined;
    case etOpenSquare:    return C2::EndType::Square;
    case etOpenRound:     return C2::EndType::Round;
    default:                          return C2::EndType::Butt;
    }
}

inline int64_t px(const Point &pt) { return pt.x(); }
inline int64_t py(const Point &pt) { return pt.y(); }
inline int64_t px(const C2::Point64 &pt) { return pt.x; }
inline int64_t py(const C2::Point64 &pt) { return pt.y; }

template<typename PathsProvider>
C2::Paths64 to_paths64(PathsProvider &&paths)
{
    C2::Paths64 out;
    out.reserve(paths.size());
    for (const Points &path : paths) {
        C2::Path64 &dst = out.emplace_back();
        if constexpr (sizeof(Point) == sizeof(C2::Point64) && std::is_same_v<coord_t, int64_t>) {
            const C2::Point64 *first = reinterpret_cast<const C2::Point64*>(path.data());
            dst.assign(first, first + path.size());
        } else {
            dst.reserve(path.size());
            for (const Point &pt : path)
                dst.emplace_back(pt.x(), pt.y());
        }
    }
    return out;
}

template<class PathT>
bool append_offset_path(C2::Paths64 &out, const PathT &path, double shortest, C2::EndType end)
{
    int high = int(path.size()) - 1;
    if (high < 0)
        return false;
    const double shortest2 = shortest * shortest;
    auto same = [shortest2](const auto &a, const auto &b) {
        const double dx = double(px(a) - px(b));
        const double dy = double(py(a) - py(b));
        return shortest2 > 0. ? dx * dx + dy * dy < shortest2 : dx == 0. && dy == 0.;
    };
    if (end == C2::EndType::Polygon || end == C2::EndType::Joined)
        while (high > 0 && same(path[high], path[0]))
            -- high;
    int apart = 1;
    while (apart <= high && ! same(path[apart], path[apart - 1]))
        ++ apart;
    C2::Path64 dst;
    dst.reserve(high + 1);
    if constexpr (sizeof(path[0]) == sizeof(C2::Point64) && std::is_same_v<coord_t, int64_t>) {
        const C2::Point64 *first = reinterpret_cast<const C2::Point64*>(path.data());
        dst.assign(first, first + apart);
    } else
        for (int i = 0; i < apart; ++ i)
            dst.emplace_back(px(path[i]), py(path[i]));
    for (int i = apart, last = apart - 1; i <= high; ++ i)
        if (! same(path[i], path[last])) {
            dst.emplace_back(px(path[i]), py(path[i]));
            last = i;
        }
    if (end == C2::EndType::Polygon && dst.size() < 3)
        return false;
    out.emplace_back(std::move(dst));
    return true;
}

inline Points c2_to_points(const C2::Path64 &path)
{
    if constexpr (sizeof(Point) == sizeof(C2::Point64) && std::is_same_v<coord_t, int64_t>) {
        const Point *first = reinterpret_cast<const Point*>(path.data());
        return Points(first, first + path.size());
    }
    Points out;
    out.reserve(path.size());
    for (const C2::Point64 &pt : path)
        out.emplace_back(pt.x, pt.y);
    return out;
}

Polygons c2_to_polygons(const C2::Paths64 &paths)
{
    Polygons out;
    out.reserve(paths.size());
    for (const C2::Path64 &path : paths)
        out.emplace_back().points = c2_to_points(path);
    return out;
}

Polylines c2_to_polylines(const C2::Paths64 &paths)
{
    Polylines out;
    out.reserve(paths.size());
    for (const C2::Path64 &path : paths)
        out.emplace_back(c2_to_points(path));
    return out;
}

size_t c2_count_expolygons(const C2::PolyPath64 &outer)
{
    size_t cnt = 1;
    for (const auto &hole : outer)
        for (const auto &island : *hole)
            cnt += c2_count_expolygons(*island);
    return cnt;
}

void c2_append_expolygons(const C2::PolyPath64 &outer, ExPolygons &out, std::vector<const C2::Path64*> &stray_holes)
{
    if (C2::Area(outer.Polygon()) < 0.) {
        stray_holes.emplace_back(&outer.Polygon());
        for (const auto &island : outer)
            c2_append_expolygons(*island, out, stray_holes);
        return;
    }
    const size_t idx = out.size();
    out.emplace_back().contour.points = c2_to_points(outer.Polygon());
    out[idx].holes.reserve(outer.Count());
    for (const auto &child : outer)
        if (C2::Area(child->Polygon()) > 0.)
            c2_append_expolygons(*child, out, stray_holes);
        else {
            out[idx].holes.emplace_back().points = c2_to_points(child->Polygon());
            for (const auto &island : *child)
                c2_append_expolygons(*island, out, stray_holes);
        }
}

std::optional<Point> interior_point(const Polygon &polygon)
{
    std::vector<coord_t> heights;
    heights.reserve(polygon.size());
    for (const Point &pt : polygon.points)
        heights.emplace_back(pt.y());
    std::sort(heights.begin(), heights.end());
    heights.erase(std::unique(heights.begin(), heights.end()), heights.end());
    std::vector<std::pair<coord_t, coord_t>> bands;
    for (size_t i = 1; i < heights.size(); ++ i)
        if (heights[i] - heights[i - 1] >= 2)
            bands.emplace_back(heights[i - 1], heights[i]);
    std::sort(bands.begin(), bands.end(), [](const auto &a, const auto &b) { return a.second - a.first > b.second - b.first; });
    std::vector<double> crossings;
    for (const auto &[low, high] : bands) {
        const coord_t y = low + (high - low) / 2;
        crossings.clear();
        for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i ++) {
            const Point &a = polygon.points[j];
            const Point &b = polygon.points[i];
            if ((a.y() > y) != (b.y() > y))
                crossings.emplace_back(double(a.x()) + double(y - a.y()) * double(b.x() - a.x()) / double(b.y() - a.y()));
        }
        std::sort(crossings.begin(), crossings.end());
        double left = 0., right = 0.;
        for (size_t i = 1; i < crossings.size(); i += 2)
            if (crossings[i] - crossings[i - 1] > right - left) {
                left  = crossings[i - 1];
                right = crossings[i];
            }
        if (const Point pt(coord_t(std::round(0.5 * (left + right))), y); right > left && contains(polygon, pt, false))
            return pt;
    }
    return std::nullopt;
}

bool path_encloses(const Polygon &outer, const Polygon &inner)
{
    static constexpr double touching = 3.;
    for (const Point &pt : inner.points)
        if (! outer.on_boundary(pt, touching))
            return contains(outer, pt, true);
    const std::optional<Point> pt = interior_point(inner);
    return pt && contains(outer, *pt, true);
}

void c2_attach_stray_holes(ExPolygons &out, size_t first, const std::vector<const C2::Path64*> &stray_holes)
{
    if (stray_holes.empty())
        return;
    using Tree = AABBTreeIndirect::Tree<2, coord_t>;
    std::vector<AABBTreeIndirect::BoundingBoxWrapper> bboxes;
    bboxes.reserve(out.size() - first);
    for (size_t i = first; i < out.size(); ++ i)
        bboxes.emplace_back(i, get_extents(out[i].contour));
    Tree tree;
    tree.build_modify_input(bboxes);
    std::vector<double> areas(out.size(), 0.);
    std::vector<size_t> candidates;
    for (const C2::Path64 *path : stray_holes) {
        Polygon hole;
        hole.points = c2_to_points(*path);
        const double            hole_area = - C2::Area(*path);
        const BoundingBox       bbox      = get_extents(hole);
        const Tree::BoundingBox hole_bbox(bbox.min, bbox.max);
        candidates.clear();
        AABBTreeIndirect::traverse(tree,
            [&hole_bbox](const Tree::Node &node) { return node.bbox.contains(hole_bbox); },
            [&candidates](const Tree::Node &node) { candidates.emplace_back(node.idx); return true; });
        for (size_t idx : candidates)
            if (areas[idx] == 0.)
                areas[idx] = out[idx].contour.area();
        std::sort(candidates.begin(), candidates.end(), [&areas](size_t a, size_t b) { return areas[a] < areas[b]; });
        auto larger = std::upper_bound(candidates.begin(), candidates.end(), hole_area, [&areas](double area, size_t idx) { return area < areas[idx]; });
        if (auto it = std::find_if(larger, candidates.end(), [&out, &hole](size_t idx) { return path_encloses(out[idx].contour, hole); });
            it == candidates.end()) {
            hole.reverse();
            out.emplace_back().contour = std::move(hole);
        } else
            out[*it].holes.emplace_back(std::move(hole));
    }
}

ExPolygons c2_to_expolygons(const C2::PolyTree64 &tree)
{
    size_t cnt = 0;
    for (const auto &outer : tree)
        cnt += c2_count_expolygons(*outer);
    ExPolygons out;
    out.reserve(cnt);
    std::vector<const C2::Path64*> stray_holes;
    for (const auto &outer : tree)
        c2_append_expolygons(*outer, out, stray_holes);
    c2_attach_stray_holes(out, 0, stray_holes);
    return out;
}

static_assert(sizeof(Point) == 2 * sizeof(coord_t) && alignof(Point) >= alignof(coord_t));

struct ScopedClipper64
{
    C2::Clipper64                 *ptr;
    std::vector<C2::PathView64>   *views;
    bool                           borrowed;
    std::optional<C2::Clipper64>   fallback;
    std::vector<C2::PathView64>    fallback_views;

    ScopedClipper64()
    {
        thread_local C2::Clipper64               tl_clipper;
        thread_local std::vector<C2::PathView64> tl_views;
        thread_local bool                        tl_in_use = false;
        in_use_flag = &tl_in_use;
        if (! tl_in_use) {
            tl_in_use = true;
            ptr       = &tl_clipper;
            views     = &tl_views;
            borrowed  = true;
        } else {
            fallback.emplace();
            ptr      = &(*fallback);
            views    = &fallback_views;
            borrowed = false;
        }
    }

    ~ScopedClipper64()
    {
        if (borrowed) {
            ptr->ClearReuse();
            views->clear();
            if (views->capacity() > 4096)
                std::vector<C2::PathView64>().swap(*views);
            *in_use_flag = false;
        }
    }

    C2::Clipper64 &get() { return *ptr; }

    template<typename PathsProvider>
    void add_subject(PathsProvider &&paths)
    {
        if constexpr (std::is_same_v<coord_t, int64_t>) {
            views->clear();
            views->reserve(paths.size());
            for (const Points &p : paths)
                views->push_back(C2::PathView64{ p.empty() ? nullptr : reinterpret_cast<const int64_t *>(p.data()->data()), p.size() });
            ptr->AddSubjectView(views->data(), views->size());
        } else {
            ptr->AddSubject(to_paths64(std::forward<PathsProvider>(paths)));
        }
    }

    template<typename PathsProvider>
    void add_open_subject(PathsProvider &&paths)
    {
        if constexpr (std::is_same_v<coord_t, int64_t>) {
            views->clear();
            views->reserve(paths.size());
            for (const Points &p : paths)
                views->push_back(C2::PathView64{ p.empty() ? nullptr : reinterpret_cast<const int64_t *>(p.data()->data()), p.size() });
            ptr->AddOpenSubjectView(views->data(), views->size());
        } else {
            ptr->AddOpenSubject(to_paths64(std::forward<PathsProvider>(paths)));
        }
    }

    template<typename PathsProvider>
    void add_clip(PathsProvider &&paths)
    {
        if constexpr (std::is_same_v<coord_t, int64_t>) {
            views->clear();
            views->reserve(paths.size());
            for (const Points &p : paths)
                views->push_back(C2::PathView64{ p.empty() ? nullptr : reinterpret_cast<const int64_t *>(p.data()->data()), p.size() });
            ptr->AddClipView(views->data(), views->size());
        } else {
            ptr->AddClip(to_paths64(std::forward<PathsProvider>(paths)));
        }
    }

    bool execute_polygons(C2::ClipType type, C2::FillRule fill, Polygons &out)
    {
        if constexpr (std::is_same_v<coord_t, int64_t>) {
            return ptr->ExecuteDirectReuse(type, fill, &out, alloc_polygon_direct, finish_polygon_direct, false);
        } else {
            C2::Paths64 tmp;
            if (! ptr->ExecuteReuse(type, fill, tmp))
                return false;
            out = c2_to_polygons(tmp);
            return true;
        }
    }

    bool execute_polylines(C2::ClipType type, C2::FillRule fill, Polylines &out)
    {
        if constexpr (std::is_same_v<coord_t, int64_t>) {
            return ptr->ExecuteDirectReuse(type, fill, &out, alloc_polyline_direct, finish_polyline_direct, true);
        } else {
            C2::Paths64 closed, open;
            if (! ptr->Execute(type, fill, closed, open))
                return false;
            out = c2_to_polylines(open);
            return true;
        }
    }

private:
    bool *in_use_flag;

    static int64_t *alloc_polygon_direct(void *ctx, size_t count, bool)
    {
        auto    *out = static_cast<Polygons *>(ctx);
        Polygon &p   = out->emplace_back();
        p.points.resize(count);
        return reinterpret_cast<int64_t *>(p.points.data()->data());
    }

    static void finish_polygon_direct(void *ctx, size_t actual, bool)
    {
        auto *out = static_cast<Polygons *>(ctx);
        if (actual == 0)
            out->pop_back();
        else
            out->back().points.resize(actual);
    }

    static int64_t *alloc_polyline_direct(void *ctx, size_t count, bool is_open)
    {
        if (! is_open) {
            thread_local std::vector<int64_t> discard;
            discard.resize(count * 2);
            return discard.data();
        }
        auto     *out = static_cast<Polylines *>(ctx);
        Polyline &pl  = out->emplace_back();
        pl.points.resize(count);
        return reinterpret_cast<int64_t *>(pl.points.data()->data());
    }

    static void finish_polyline_direct(void *ctx, size_t actual, bool is_open)
    {
        if (! is_open)
            return;
        auto *out = static_cast<Polylines *>(ctx);
        if (actual == 0)
            out->pop_back();
        else
            out->back().points.resize(actual);
    }
};

bool c2_nothing_left(C2::ClipType type, size_t subject_size, size_t clip_size)
{
    return (type == C2::ClipType::Intersection && (subject_size == 0 || clip_size == 0)) || (type == C2::ClipType::Difference && subject_size == 0) ||
        (subject_size == 0 && clip_size == 0);
}

static_assert(sizeof(C2::Point64) == 2 * sizeof(int64_t));

inline C2::PathView64 c2_view(const C2::Path64 &path) { return { path.empty() ? nullptr : &path.data()->x, path.size() }; }
inline C2::PathView64 c2_view(const Points &path) { return { path.empty() ? nullptr : reinterpret_cast<const int64_t *>(path.data()->data()), path.size() }; }

template<class PathsT>
std::vector<C2::PathView64> c2_views(const PathsT &paths)
{
    std::vector<C2::PathView64> out;
    out.reserve(paths.size());
    for (const auto &path : paths)
        out.emplace_back(c2_view(path));
    return out;
}

template<class TSubject, class TClip, class... TOut>
bool c2_clip_near(C2::ClipType type, const TSubject &subject, const TClip &clip, C2::FillRule fill, bool open, TOut &...out)
{
    static constexpr size_t too_small = 64;
    if constexpr (! std::is_same_v<coord_t, int64_t>)
        return false;
    if (type != C2::ClipType::Intersection && type != C2::ClipType::Difference)
        return false;
    size_t count = 0;
    for (const auto &path : subject)
        count += path.size();
    for (const auto &path : clip)
        count += path.size();
    if (count < too_small)
        return false;
    C2::PathIndex64 subject_index(c2_views(subject), C2::PathType::Subject, open);
    C2::PathIndex64 clip_index(c2_views(clip), C2::PathType::Clip, false);
    if (! C2::PathIndex64::WorthNarrowing(type, subject_index, clip_index))
        return false;
    ScopedClipper64 scoped;
    scoped.get().PreserveCollinear(false);
    return scoped.get().ExecuteNear(type, fill, subject_index, clip_index, out...);
}

template<class TOut>
void c2_clip(C2::ClipType type, const C2::Paths64 &subject, const C2::Paths64 &clip, C2::FillRule fill, TOut &out)
{
    if (c2_nothing_left(type, subject.size(), clip.size()) || c2_clip_near(type, subject, clip, fill, false, out))
        return;
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    clipper.AddSubject(subject);
    if (! clip.empty())
        clipper.AddClip(clip);
    if (! clipper.ExecuteReuse(type, fill, out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
}

Polylines c2_clip_open(C2::ClipType type, const C2::Paths64 &subject, const C2::Paths64 &clip)
{
    if (subject.empty())
        return {};
    if (clip.empty() && type == C2::ClipType::Intersection)
        return {};
    if (C2::Paths64 closed, open; c2_clip_near(type, subject, clip, C2::FillRule::NonZero, true, closed, open))
        return c2_to_polylines(open);
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    clipper.AddOpenSubject(subject);
    if (! clip.empty())
        clipper.AddClip(clip);
    Polylines out;
    if (! scoped.execute_polylines(type, C2::FillRule::NonZero, out))
        throw Slic3r::RuntimeError("Clipper2 open-path clipping failed.");
    return out;
}

void c2_offset_setup(C2::ClipperOffset &co, float delta, JoinType joinType, double miterLimit)
{
    const double max_arc_tolerance = std::abs(delta) * 0.25;
    if (joinType == jtRound)
        co.ArcTolerance(miterLimit > 0. ? std::min(miterLimit, max_arc_tolerance) : 0.25);
    else {
        co.MiterLimit(std::max(miterLimit, 2.));
        co.ArcTolerance(std::min(0.25, max_arc_tolerance));
    }
}

bool c2_offset_as_group(const C2::Paths64 &paths, const std::vector<double> &areas)
{
    std::vector<C2::Rect64> contours;
    for (size_t i = 0; i < paths.size(); ++ i)
        if (areas[i] > 0.)
            contours.emplace_back(C2::GetBounds(paths[i]));
    for (size_t i = 0; i < paths.size(); ++ i)
        if (areas[i] < 0.) {
            const C2::Rect64 hole = C2::GetBounds(paths[i]);
            if (std::none_of(contours.begin(), contours.end(), [&hole](const C2::Rect64 &r) {
                    return r.left < hole.left && r.right > hole.right && r.top < hole.top && r.bottom > hole.bottom;
                }))
                return false;
        }
    return true;
}

template<class TOut>
void c2_offset_closed_paths(C2::Paths64 &&paths, float delta, JoinType joinType, double miterLimit, TOut &out)
{
    std::vector<double> areas;
    areas.reserve(paths.size());
    for (const C2::Path64 &path : paths)
        areas.emplace_back(C2::Area(path));
    C2::ClipperOffset co;
    c2_offset_setup(co, delta, joinType, miterLimit);
    if (c2_offset_as_group(paths, areas)) {
        if (delta < 0. && std::all_of(areas.begin(), areas.end(), [](double a) { return a == 0.; }))
            return;
        co.AddPaths(std::move(paths), to_c2(joinType), C2::EndType::Polygon);
        co.Execute(delta, out);
        return;
    }
    C2::Paths64 offsetted, single;
    for (size_t i = 0; i < paths.size(); ++ i) {
        if (areas[i] == 0. && delta < 0.)
            continue;
        co.Clear();
        co.AddPath(paths[i], to_c2(joinType), C2::EndType::Polygon);
        co.Execute(areas[i] < 0. ? - delta : delta, single);
        append(offsetted, std::move(single));
    }
    c2_clip(C2::ClipType::Union, offsetted, {}, delta > 0. ? C2::FillRule::NonZero : C2::FillRule::Positive, out);
}

template<class PathsT, class TOut>
void c2_offset_closed(PathsT &&src, float delta, JoinType joinType, double miterLimit, TOut &out)
{
    if (src.size() == 0)
        return;
    const double shortest = std::abs(delta * ClipperOffsetShortestEdgeFactor);
    C2::Paths64  paths;
    paths.reserve(src.size());
    for (const auto &path : src)
        append_offset_path(paths, path, shortest, C2::EndType::Polygon);
    if (paths.empty())
        return;
    c2_offset_closed_paths(std::move(paths), delta, joinType, miterLimit, out);
}

template<class PathsProvider, class TOut>
void c2_offset2_closed(PathsProvider &&src, float delta1, float delta2, JoinType joinType, double miterLimit, TOut &out)
{
    C2::Paths64 first;
    c2_offset_closed(std::forward<PathsProvider>(src), delta1, joinType, miterLimit, first);
    c2_offset_closed(first, delta2, joinType, miterLimit, out);
}

inline const ExPolygon& expolygon_of(const ExPolygon &expoly) { return expoly; }
inline const ExPolygon& expolygon_of(const ExPolygon *expoly) { return *expoly; }
inline const ExPolygon& expolygon_of(const Surface &surface) { return surface.expolygon; }
inline const ExPolygon& expolygon_of(const Surface *surface) { return surface->expolygon; }

template<class ExPolygonRange, class TOut>
void c2_offset_expolygons(const ExPolygonRange &src, float delta, JoinType joinType, double miterLimit, TOut &out)
{
    const double shortest = std::abs(delta * ClipperOffsetShortestEdgeFactor);
    C2::Paths64  paths;
    for (const auto &item : src) {
        const ExPolygon &expoly = expolygon_of(item);
        if (! append_offset_path(paths, expoly.contour.points, shortest, C2::EndType::Polygon))
            continue;
        if (const double area = C2::Area(paths.back()); area == 0.) {
            if (delta < 0.)
                paths.pop_back();
            continue;
        } else if (area < 0.)
            std::reverse(paths.back().begin(), paths.back().end());
        for (const Polygon &hole : expoly.holes)
            if (append_offset_path(paths, hole.points, shortest, C2::EndType::Polygon)) {
                if (const double area = C2::Area(paths.back()); area == 0.)
                    paths.pop_back();
                else if (area > 0.)
                    std::reverse(paths.back().begin(), paths.back().end());
            }
    }
    if (paths.empty())
        return;
    C2::ClipperOffset co;
    c2_offset_setup(co, delta, joinType, miterLimit);
    co.AddPaths(std::move(paths), to_c2(joinType), C2::EndType::Polygon);
    co.Execute(delta, out);
}

template<class ExPolygonRange>
Polygons c2_expolygons_offset(const ExPolygonRange &src, float delta, JoinType joinType, double miterLimit)
{
    C2::Paths64 out;
    c2_offset_expolygons(src, delta, joinType, miterLimit, out);
    return c2_to_polygons(out);
}

template<class ExPolygonRange>
ExPolygons c2_expolygons_offset_ex(const ExPolygonRange &src, float delta, JoinType joinType, double miterLimit)
{
    C2::PolyTree64 out;
    c2_offset_expolygons(src, delta, joinType, miterLimit, out);
    return c2_to_expolygons(out);
}

template<class PathsProvider>
Polygons c2_offset_lines(PathsProvider &&src, float delta, JoinType joinType, double miterLimit, EndType endType)
{
    C2::Paths64 out;
    if (endType == etClosedPolygon) {
        c2_offset_closed(std::forward<PathsProvider>(src), delta, joinType, miterLimit, out);
        return c2_to_polygons(out);
    }
    if (src.size() == 0)
        return {};
    const C2::EndType end      = to_c2(endType);
    const double      shortest = std::abs(delta * ClipperOffsetShortestEdgeFactor);
    C2::Paths64       paths;
    paths.reserve(src.size());
    for (const Points &path : src)
        append_offset_path(paths, path, shortest, end);
    if (paths.empty())
        return {};
    C2::ClipperOffset co;
    c2_offset_setup(co, delta, joinType, miterLimit);
    co.AddPaths(std::move(paths), to_c2(joinType), end);
    co.Execute(delta, out);
    return c2_to_polygons(out);
}

template<class PathsProvider>
C2::Paths64 c2_clip_paths(PathsProvider &&clip, ApplySafetyOffset do_safety_offset)
{
    if (clip.size() == 0)
        return {};
    if (do_safety_offset == ApplySafetyOffset::No)
        return to_paths64(std::forward<PathsProvider>(clip));
    C2::Paths64 out;
    c2_offset_closed(std::forward<PathsProvider>(clip), ClipperSafetyOffset, DefaultJoinType, DefaultMiterLimit, out);
    return out;
}

}

Slic3r::Polygons offset(const Slic3r::Polygon &polygon, const float delta, JoinType joinType, double miterLimit)
{
    C2::Paths64 paths;
    if (! append_offset_path(paths, polygon.points, std::abs(delta * ClipperOffsetShortestEdgeFactor), C2::EndType::Polygon))
        return {};
    const double area = C2::Area(paths.front());
    if (area == 0. && delta < 0.)
        return {};
    C2::ClipperOffset co;
    c2_offset_setup(co, delta, joinType, miterLimit);
    co.AddPaths(std::move(paths), to_c2(joinType), C2::EndType::Polygon);
    C2::Paths64 out;
    co.Execute(area < 0. ? - delta : delta, out);
    return c2_to_polygons(out);
}

Slic3r::Polygons offset(const Slic3r::Polygons &polygons, const float delta, JoinType joinType, double miterLimit)
{
    C2::Paths64 out;
    c2_offset_closed(ClipperUtils::PolygonsProvider(polygons), delta, joinType, miterLimit, out);
    return c2_to_polygons(out);
}
Slic3r::ExPolygons offset_ex(const Slic3r::Polygons &polygons, const float delta, JoinType joinType, double miterLimit)
{
    C2::PolyTree64 out;
    c2_offset_closed(ClipperUtils::PolygonsProvider(polygons), delta, joinType, miterLimit, out);
    return c2_to_expolygons(out);
}

Slic3r::Polygons offset(const Slic3r::Polyline &polyline, const float delta, JoinType joinType, double miterLimit, EndType end_type)
    { assert(delta > 0); return c2_offset_lines(ClipperUtils::SinglePathProvider(polyline.points), delta, joinType, miterLimit, end_type); }

Slic3r::Polygons offset(const Slic3r::Polyline3 &polyline, const float delta, JoinType joinType, double miterLimit, EndType end_type)
{
    assert(delta > 0);
    return c2_offset_lines(ClipperUtils::SinglePathProvider(polyline.to_polyline().points), delta, joinType, miterLimit, end_type);
}
Slic3r::Polygons offset(const Slic3r::Polylines &polylines, const float delta, JoinType joinType, double miterLimit, EndType end_type)
    { assert(delta > 0); return c2_offset_lines(ClipperUtils::PolylinesProvider(polylines), delta, joinType, miterLimit, end_type); }

Polygons contour_to_polygons(const Polygon &polygon, const float line_width, JoinType join_type, double miter_limit)
    { assert(line_width > 1.f); return c2_offset_lines(ClipperUtils::SinglePathProvider(polygon.points), line_width / 2, join_type, miter_limit, etClosedLine); }
Polygons contour_to_polygons(const Polygons &polygons, const float line_width, JoinType join_type, double miter_limit)
    { assert(line_width > 1.f); return c2_offset_lines(ClipperUtils::PolygonsProvider(polygons), line_width / 2, join_type, miter_limit, etClosedLine); }

Slic3r::Polygons offset(const Slic3r::ExPolygon &expolygon, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset(std::array<const ExPolygon*, 1>{ &expolygon }, delta, joinType, miterLimit); }
Slic3r::Polygons offset(const Slic3r::ExPolygons &expolygons, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset(expolygons, delta, joinType, miterLimit); }
Slic3r::Polygons offset(const Slic3r::Surfaces &surfaces, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset(surfaces, delta, joinType, miterLimit); }
Slic3r::Polygons offset(const Slic3r::SurfacesPtr &surfaces, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset(surfaces, delta, joinType, miterLimit); }
Slic3r::ExPolygons offset_ex(const Slic3r::ExPolygon &expolygon, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset_ex(std::array<const ExPolygon*, 1>{ &expolygon }, delta, joinType, miterLimit); }
Slic3r::ExPolygons offset_ex(const Slic3r::ExPolygons &expolygons, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset_ex(expolygons, delta, joinType, miterLimit); }
Slic3r::ExPolygons offset_ex(const Slic3r::Surfaces &surfaces, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset_ex(surfaces, delta, joinType, miterLimit); }
Slic3r::ExPolygons offset_ex(const Slic3r::SurfacesPtr &surfaces, const float delta, JoinType joinType, double miterLimit)
    { return c2_expolygons_offset_ex(surfaces, delta, joinType, miterLimit); }

Polygons offset2(const ExPolygons &expolygons, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    C2::Paths64 first, out;
    c2_offset_expolygons(expolygons, delta1, joinType, miterLimit, first);
    c2_offset_closed(first, delta2, joinType, miterLimit, out);
    return c2_to_polygons(out);
}
ExPolygons offset2_ex(const ExPolygons &expolygons, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    C2::Paths64    first;
    C2::PolyTree64 out;
    c2_offset_expolygons(expolygons, delta1, joinType, miterLimit, first);
    c2_offset_closed(first, delta2, joinType, miterLimit, out);
    return c2_to_expolygons(out);
}
ExPolygons offset2_ex(const Surfaces &surfaces, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    C2::Paths64    first;
    C2::PolyTree64 out;
    c2_offset_expolygons(surfaces, delta1, joinType, miterLimit, first);
    c2_offset_closed(first, delta2, joinType, miterLimit, out);
    return c2_to_expolygons(out);
}

Slic3r::Polygons closing(const Slic3r::Polygons &polygons, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    assert(delta1 > 0);
    assert(delta2 > 0);
    C2::Paths64 out;
    c2_offset2_closed(ClipperUtils::PolygonsProvider(polygons), delta1, - delta2, joinType, miterLimit, out);
    return c2_to_polygons(out);
}
Slic3r::ExPolygons closing_ex(const Slic3r::Polygons &polygons, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    assert(delta1 > 0);
    assert(delta2 > 0);
    C2::PolyTree64 out;
    c2_offset2_closed(ClipperUtils::PolygonsProvider(polygons), delta1, - delta2, joinType, miterLimit, out);
    return c2_to_expolygons(out);
}
Slic3r::ExPolygons closing_ex(const Slic3r::Surfaces &surfaces, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    assert(delta1 > 0);
    assert(delta2 > 0);
    C2::PolyTree64 out;
    c2_offset2_closed(ClipperUtils::SurfacesProvider(surfaces), delta1, - delta2, joinType, miterLimit, out);
    return c2_to_expolygons(out);
}

Slic3r::Polygons opening(const Slic3r::Polygons &polygons, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    assert(delta1 > 0);
    assert(delta2 > 0);
    C2::Paths64 out;
    c2_offset2_closed(ClipperUtils::PolygonsProvider(polygons), - delta1, delta2, joinType, miterLimit, out);
    return c2_to_polygons(out);
}
Slic3r::Polygons opening(const Slic3r::ExPolygons &expolygons, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    assert(delta1 > 0);
    assert(delta2 > 0);
    C2::Paths64 out;
    c2_offset2_closed(ClipperUtils::ExPolygonsProvider(expolygons), - delta1, delta2, joinType, miterLimit, out);
    return c2_to_polygons(out);
}
Slic3r::Polygons opening(const Slic3r::Surfaces &surfaces, const float delta1, const float delta2, JoinType joinType, double miterLimit)
{
    assert(delta1 > 0);
    assert(delta2 > 0);
    C2::Paths64 out;
    c2_offset2_closed(ClipperUtils::SurfacesProvider(surfaces), - delta1, delta2, joinType, miterLimit, out);
    return c2_to_polygons(out);
}

template<class TSubj, class TClip>
static inline Polygons _clipper(ClipType clipType, TSubj &&subject, TClip &&clip, ApplySafetyOffset do_safety_offset)
{
    assert(do_safety_offset == ApplySafetyOffset::No || clipType != ctUnion);
    if (subject.size() == 0 && (clipType == ctIntersection || clipType == ctDifference || clip.size() == 0))
        return {};
    if (clip.size() == 0 && clipType == ctIntersection)
        return {};
    C2::Paths64 safety_clip;
    const bool  use_safety = do_safety_offset == ApplySafetyOffset::Yes && clip.size() > 0;
    if (use_safety)
        c2_offset_closed(std::forward<TClip>(clip), ClipperSafetyOffset, DefaultJoinType, DefaultMiterLimit, safety_clip);
    if (use_safety && safety_clip.empty() && clipType == ctIntersection)
        return {};
    C2::Paths64 near_out;
    if (use_safety ? c2_clip_near(to_c2(clipType), subject, safety_clip, C2::FillRule::NonZero, false, near_out) :
                     c2_clip_near(to_c2(clipType), subject, clip, C2::FillRule::NonZero, false, near_out))
        return c2_to_polygons(near_out);
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    if (subject.size() > 0)
        scoped.add_subject(std::forward<TSubj>(subject));
    if (use_safety) {
        if (! safety_clip.empty())
            clipper.AddClip(safety_clip);
    } else if (clip.size() > 0)
        scoped.add_clip(std::forward<TClip>(clip));
    Polygons out;
    if (! scoped.execute_polygons(to_c2(clipType), C2::FillRule::NonZero, out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    return out;
}

Slic3r::Polygons diff(const Slic3r::Polygon &subject, const Slic3r::Polygon &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctDifference, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::SinglePathProvider(clip.points), do_safety_offset); }
Slic3r::Polygons diff(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctDifference, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons diff_clipped(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset) 
    { return diff(subject, ClipperUtils::clip_clipper_polygons_with_subject_bbox(clip, get_extents(subject).inflated(SCALED_EPSILON)), do_safety_offset); }
Slic3r::ExPolygons diff_clipped(const Slic3r::ExPolygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return diff_ex(subject, ClipperUtils::clip_clipper_polygons_with_subject_bbox(clip, get_extents(subject).inflated(SCALED_EPSILON)), do_safety_offset); }
Slic3r::ExPolygons diff_clipped(const Slic3r::ExPolygons & subject, const Slic3r::ExPolygons & clip, ApplySafetyOffset do_safety_offset)
{
    return diff_ex(subject, ClipperUtils::clip_clipper_polygons_with_subject_bbox(clip, get_extents(subject).inflated(SCALED_EPSILON)), do_safety_offset);
}
Slic3r::Polygons diff(const Slic3r::Polygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctDifference, ClipperUtils::PolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons diff(const Slic3r::ExPolygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctDifference, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons diff(const Slic3r::ExPolygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctDifference, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons diff(const Slic3r::Surfaces &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctDifference, ClipperUtils::SurfacesProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Polygon &subject, const Slic3r::Polygon &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::SinglePathProvider(clip.points), do_safety_offset); }
Slic3r::Polygons intersection_clipped(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset) 
    { return intersection(subject, ClipperUtils::clip_clipper_polygons_with_subject_bbox(clip, get_extents(subject).inflated(SCALED_EPSILON)), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Polygons &subject, const Slic3r::ExPolygon &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::PolygonsProvider(subject), ClipperUtils::ExPolygonProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, PolyFillType fill_type)
{
    if (subject.empty() || clip.empty())
        return {};
    if (C2::Paths64 near_out; c2_clip_near(C2::ClipType::Intersection, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), to_c2(fill_type), false, near_out))
        return c2_to_polygons(near_out);
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::PolygonsProvider(subject));
    scoped.add_clip(ClipperUtils::PolygonsProvider(clip));
    Polygons out;
    if (! scoped.execute_polygons(C2::ClipType::Intersection, to_c2(fill_type), out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    return out;
}
Slic3r::Polygons intersection(const Slic3r::ExPolygon &subject, const Slic3r::ExPolygon &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::ExPolygonProvider(subject), ClipperUtils::ExPolygonProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::ExPolygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::ExPolygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Surfaces &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::SurfacesProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Surfaces &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper(ctIntersection, ClipperUtils::SurfacesProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::Polygons intersection(const Slic3r::Polygons& subject, const Slic3r::Polygon& clip, ApplySafetyOffset do_safety_offset)
{
    Slic3r::Polygons clip_temp;
    clip_temp.push_back(clip);
    return intersection(subject, clip_temp, do_safety_offset);
}

Slic3r::Polygons union_(const Slic3r::Polygons &subject)
    { return _clipper(ctUnion, ClipperUtils::PolygonsProvider(subject), ClipperUtils::EmptyPathsProvider(), ApplySafetyOffset::No); }
Slic3r::Polygons union_(const Slic3r::ExPolygons &subject)
    { return _clipper(ctUnion, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::EmptyPathsProvider(), ApplySafetyOffset::No); }
Slic3r::Polygons union_(const Slic3r::Polygons &subject, const PolyFillType fillType)
{
    if (subject.empty())
        return {};
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::PolygonsProvider(subject));
    Polygons out;
    if (! scoped.execute_polygons(C2::ClipType::Union, to_c2(fillType), out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    return out;
}

Slic3r::Polygons union_(const Slic3r::Polygons &subject, const Slic3r::Polygons &subject2)
    {
        Polygons polys = subject;
        for (const Polygon& poly : subject2)
            polys.push_back(poly);
        return union_(polys);
    }

template <typename TSubject, typename TClip>
static ExPolygons _clipper_ex(ClipType clipType, TSubject &&subject,  TClip &&clip, ApplySafetyOffset do_safety_offset, PolyFillType fill_type = pftNonZero)
{
    assert(do_safety_offset == ApplySafetyOffset::No || clipType != ctUnion);
    if (subject.size() == 0 && (clipType == ctIntersection || clipType == ctDifference || clip.size() == 0))
        return {};
    if (clip.size() == 0 && clipType == ctIntersection)
        return {};
    C2::Paths64 safety_clip;
    const bool  use_safety = do_safety_offset == ApplySafetyOffset::Yes && clip.size() > 0;
    if (use_safety)
        c2_offset_closed(std::forward<TClip>(clip), ClipperSafetyOffset, DefaultJoinType, DefaultMiterLimit, safety_clip);
    if (use_safety && safety_clip.empty() && clipType == ctIntersection)
        return {};
    C2::PolyTree64 near_out;
    if (use_safety ? c2_clip_near(to_c2(clipType), subject, safety_clip, to_c2(fill_type), false, near_out) :
                     c2_clip_near(to_c2(clipType), subject, clip, to_c2(fill_type), false, near_out))
        return c2_to_expolygons(near_out);
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    if (subject.size() > 0)
        scoped.add_subject(std::forward<TSubject>(subject));
    if (use_safety) {
        if (! safety_clip.empty())
            clipper.AddClip(safety_clip);
    } else if (clip.size() > 0)
        scoped.add_clip(std::forward<TClip>(clip));
    C2::PolyTree64 out;
    if (! clipper.ExecuteReuse(to_c2(clipType), to_c2(fill_type), out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    return c2_to_expolygons(out);
}

Slic3r::ExPolygons diff_ex(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::Polygons &subject, const Slic3r::Surfaces &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::PolygonsProvider(subject), ClipperUtils::SurfacesProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::Polygon &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::Polygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::PolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::ExPolygon &subject, const Slic3r::Polygon &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::ExPolygonProvider(subject), ClipperUtils::SinglePathProvider(clip.points), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::ExPolygon &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::ExPolygonProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::ExPolygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::ExPolygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::Surfaces &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::SurfacesProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::Surfaces &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::SurfacesProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::ExPolygons &subject, const Slic3r::Surfaces &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::SurfacesProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::Surfaces &subject, const Slic3r::Surfaces &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::SurfacesProvider(subject), ClipperUtils::SurfacesProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::SurfacesPtr &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::SurfacesPtrProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons diff_ex(const Slic3r::SurfacesPtr &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctDifference, ClipperUtils::SurfacesPtrProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
inline Slic3r::ExPolygons diff_ex(const Slic3r::Polygon& subject, const Slic3r::Polygons& clip, ApplySafetyOffset do_safety_offset)
{
    Slic3r::Polygons subject_temp;
    subject_temp.push_back(subject);

    return diff_ex(subject_temp, clip, do_safety_offset);
}

inline Slic3r::ExPolygons diff_ex(const Slic3r::Polygon& subject, const Slic3r::Polygon& clip, ApplySafetyOffset do_safety_offset)
{
    Slic3r::Polygons subject_temp;
    Slic3r::Polygons clip_temp;

    subject_temp.push_back(subject);
    clip_temp.push_back(clip);
    return diff_ex(subject_temp, clip_temp, do_safety_offset);
}

Slic3r::ExPolygons intersection_ex(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::ExPolygon &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::ExPolygonProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::ExPolygon& subject, const Slic3r::ExPolygon& clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::ExPolygonProvider(subject), ClipperUtils::ExPolygonProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::Polygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::PolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::ExPolygons &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::ExPolygons& subject, const Slic3r::ExPolygon& clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonProvider(clip), do_safety_offset);}
Slic3r::ExPolygons intersection_ex(const Slic3r::ExPolygon& subject, const Slic3r::ExPolygons& clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::ExPolygonProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset);}
Slic3r::ExPolygons intersection_ex(const Slic3r::ExPolygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::Surfaces &subject, const Slic3r::Polygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::SurfacesProvider(subject), ClipperUtils::PolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::Surfaces &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::SurfacesProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::Surfaces &subject, const Slic3r::Surfaces &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::SurfacesProvider(subject), ClipperUtils::SurfacesProvider(clip), do_safety_offset); }
Slic3r::ExPolygons intersection_ex(const Slic3r::SurfacesPtr &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset)
    { return _clipper_ex(ctIntersection, ClipperUtils::SurfacesPtrProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset); }

Slic3r::ExPolygons union_ex(const Slic3r::Polygons &subject, PolyFillType fill_type)
    { return _clipper_ex(ctUnion, ClipperUtils::PolygonsProvider(subject), ClipperUtils::EmptyPathsProvider(), ApplySafetyOffset::No, fill_type); }
Slic3r::ExPolygons union_ex(const Slic3r::ExPolygons &subject)
    { return _clipper_ex(ctUnion, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::EmptyPathsProvider(), ApplySafetyOffset::No); }
Slic3r::ExPolygons union_ex(const Slic3r::ExPolygons &subject, const Slic3r::Polygons &subject2)
    { return _clipper_ex(ctUnion, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::PolygonsProvider(subject2), ApplySafetyOffset::No); }
Slic3r::ExPolygons union_ex(const Slic3r::Surfaces &subject)
    { return _clipper_ex(ctUnion, ClipperUtils::SurfacesProvider(subject), ClipperUtils::EmptyPathsProvider(), ApplySafetyOffset::No); }

Slic3r::ExPolygons union_ex(const Slic3r::ExPolygons& poly1, const Slic3r::ExPolygons& poly2, bool safety_offset_)
    {
    ExPolygons expolys = poly1;
    for (const ExPolygon& expoly : poly2)
        expolys.push_back(expoly);
    return union_ex(expolys);
}

Slic3r::ExPolygons xor_ex(const Slic3r::ExPolygons &subject, const Slic3r::ExPolygon &clip, ApplySafetyOffset do_safety_offset) {
    return _clipper_ex(ctXor, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonProvider(clip), do_safety_offset);
}
Slic3r::ExPolygons xor_ex(const Slic3r::ExPolygons &subject, const Slic3r::ExPolygons &clip, ApplySafetyOffset do_safety_offset) {
    return _clipper_ex(ctXor, ClipperUtils::ExPolygonsProvider(subject), ClipperUtils::ExPolygonsProvider(clip), do_safety_offset);
}

struct PreparedClip::Data
{
    explicit Data(C2::Paths64 &&src) : paths(std::move(src)), index(c2_views(paths), C2::PathType::Clip, false) { index.BuildAll(); }
    C2::Paths64             paths;
    mutable C2::PathIndex64 index;
};

PreparedClip::PreparedClip(const Polygons &polygons) : m_data(std::make_unique<Data>(to_paths64(ClipperUtils::PolygonsProvider(polygons)))) {}
PreparedClip::PreparedClip(const ExPolygons &expolygons) : m_data(std::make_unique<Data>(to_paths64(ClipperUtils::ExPolygonsProvider(expolygons)))) {}
PreparedClip::~PreparedClip() = default;
PreparedClip::PreparedClip(PreparedClip &&) noexcept = default;
PreparedClip &PreparedClip::operator=(PreparedClip &&) noexcept = default;
bool PreparedClip::empty() const { return m_data->paths.empty(); }

template<class TSubject, class... TOut>
static bool prepared_clip(C2::ClipType type, const TSubject &subject, const PreparedClip::Data &clip, bool open, TOut &...out)
{
    C2::PathIndex64 subject_index(c2_views(subject), C2::PathType::Subject, open);
    ScopedClipper64 scoped;
    scoped.get().PreserveCollinear(false);
    return scoped.get().ExecuteNear(type, C2::FillRule::NonZero, subject_index, clip.index, out...);
}

template<class TOut, class TSubject>
static TOut prepared_clip_closed(C2::ClipType type, const TSubject &subject, const PreparedClip &clip)
{
    const C2::Paths64 &paths = clip.data().paths;
    std::conditional_t<std::is_same_v<TOut, Polygons>, C2::Paths64, C2::PolyTree64> out;
    if (! c2_nothing_left(type, subject.size(), paths.size()) && ! prepared_clip(type, subject, clip.data(), false, out))
        c2_clip(type, to_paths64(subject), paths, C2::FillRule::NonZero, out);
    if constexpr (std::is_same_v<TOut, Polygons>)
        return c2_to_polygons(out);
    else
        return c2_to_expolygons(out);
}

static Polylines prepared_clip_open(C2::ClipType type, const Polylines &subject, const PreparedClip &clip)
{
    const ClipperUtils::PolylinesProvider provider(subject);
    if (c2_nothing_left(type, subject.size(), clip.data().paths.size()))
        return {};
    if (C2::Paths64 closed, open; prepared_clip(type, provider, clip.data(), true, closed, open))
        return c2_to_polylines(open);
    return c2_clip_open(type, to_paths64(provider), clip.data().paths);
}

ExPolygons intersection_ex(const Polygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<ExPolygons>(C2::ClipType::Intersection, ClipperUtils::PolygonsProvider(subject), clip); }
ExPolygons intersection_ex(const ExPolygon &subject, const PreparedClip &clip)
    { return prepared_clip_closed<ExPolygons>(C2::ClipType::Intersection, ClipperUtils::ExPolygonProvider(subject), clip); }
ExPolygons intersection_ex(const ExPolygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<ExPolygons>(C2::ClipType::Intersection, ClipperUtils::ExPolygonsProvider(subject), clip); }
ExPolygons diff_ex(const Polygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<ExPolygons>(C2::ClipType::Difference, ClipperUtils::PolygonsProvider(subject), clip); }
ExPolygons diff_ex(const ExPolygon &subject, const PreparedClip &clip)
    { return prepared_clip_closed<ExPolygons>(C2::ClipType::Difference, ClipperUtils::ExPolygonProvider(subject), clip); }
ExPolygons diff_ex(const ExPolygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<ExPolygons>(C2::ClipType::Difference, ClipperUtils::ExPolygonsProvider(subject), clip); }
Polygons intersection(const Polygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<Polygons>(C2::ClipType::Intersection, ClipperUtils::PolygonsProvider(subject), clip); }
Polygons intersection(const ExPolygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<Polygons>(C2::ClipType::Intersection, ClipperUtils::ExPolygonsProvider(subject), clip); }
Polygons diff(const Polygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<Polygons>(C2::ClipType::Difference, ClipperUtils::PolygonsProvider(subject), clip); }
Polygons diff(const ExPolygons &subject, const PreparedClip &clip)
    { return prepared_clip_closed<Polygons>(C2::ClipType::Difference, ClipperUtils::ExPolygonsProvider(subject), clip); }
Polylines intersection_pl(const Polylines &subject, const PreparedClip &clip) { return prepared_clip_open(C2::ClipType::Intersection, subject, clip); }
Polylines diff_pl(const Polylines &subject, const PreparedClip &clip) { return prepared_clip_open(C2::ClipType::Difference, subject, clip); }

template<typename PathsProvider1, typename PathsProvider2>
Polylines _clipper_pl_open(ClipType clipType, PathsProvider1 &&subject, PathsProvider2 &&clip)
{
    if (subject.size() == 0)
        return {};
    if (clip.size() == 0 && clipType == ctIntersection)
        return {};
    if (C2::Paths64 closed, open; c2_clip_near(to_c2(clipType), subject, clip, C2::FillRule::NonZero, true, closed, open))
        return c2_to_polylines(open);
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_open_subject(std::forward<PathsProvider1>(subject));
    if (clip.size() > 0)
        scoped.add_clip(std::forward<PathsProvider2>(clip));
    Polylines out;
    if (! scoped.execute_polylines(to_c2(clipType), C2::FillRule::NonZero, out))
        throw Slic3r::RuntimeError("Clipper2 open-path clipping failed.");
    return out;
}

static void _clipper_pl_recombine(Polylines &polylines)
{
    for (size_t i = 0; i < polylines.size(); ++i) {
        for (size_t j = i+1; j < polylines.size(); ++j) {
            if (polylines[i].points.back() == polylines[j].points.front()) {
                polylines[i].points.insert(polylines[i].points.end(), polylines[j].points.begin()+1, polylines[j].points.end());
                polylines.erase(polylines.begin() + j);
                --j;
            } else if (polylines[i].points.front() == polylines[j].points.back()) {
                polylines[i].points.insert(polylines[i].points.begin(), polylines[j].points.begin(), polylines[j].points.end()-1);
                polylines.erase(polylines.begin() + j);
                --j;
            } else if (polylines[i].points.front() == polylines[j].points.front()) {
                polylines[j].reverse();
                polylines[i].points.insert(polylines[i].points.begin(), polylines[j].points.begin(), polylines[j].points.end()-1);
                polylines.erase(polylines.begin() + j);
                --j;
            } else if (polylines[i].points.back() == polylines[j].points.back()) {
                polylines[j].reverse();
                polylines[i].points.insert(polylines[i].points.end(), polylines[j].points.begin()+1, polylines[j].points.end());
                polylines.erase(polylines.begin() + j);
                --j;
            }
        }
    }
}

template<typename PathProvider1, typename PathProvider2>
Polylines _clipper_pl_closed(ClipType clipType, PathProvider1 &&subject, PathProvider2 &&clip)
{
    if (subject.size() == 0)
        return {};
    if (clip.size() == 0 && clipType == ctIntersection)
        return {};
    C2::Paths64 paths;
    paths.reserve(subject.size());
    for (const Points &poly : subject) {
        C2::Path64 &path = paths.emplace_back();
        path.reserve(poly.size() + 1);
        for (const Point &pt : poly)
            path.emplace_back(pt.x(), pt.y());
        if (! poly.empty())
            path.emplace_back(poly.front().x(), poly.front().y());
    }
    Polylines retval = c2_clip_open(to_c2(clipType), paths, to_paths64(std::forward<PathProvider2>(clip)));
    _clipper_pl_recombine(retval);
    return retval;
}

Slic3r::Polylines diff_pl(const Slic3r::Polyline& subject, const Slic3r::Polygons& clip)
    { return _clipper_pl_open(ctDifference, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::PolygonsProvider(clip)); }
Slic3r::Polylines diff_pl(const Slic3r::Polylines &subject, const Slic3r::Polygons &clip)
    { return _clipper_pl_open(ctDifference, ClipperUtils::PolylinesProvider(subject), ClipperUtils::PolygonsProvider(clip)); }
Slic3r::Polylines diff_pl(const Slic3r::Polyline &subject, const Slic3r::ExPolygon &clip)
    { return _clipper_pl_open(ctDifference, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::ExPolygonProvider(clip)); }
Slic3r::Polylines diff_pl(const Slic3r::Polylines &subject, const Slic3r::ExPolygon &clip)
    { return _clipper_pl_open(ctDifference, ClipperUtils::PolylinesProvider(subject), ClipperUtils::ExPolygonProvider(clip)); }
Slic3r::Polylines diff_pl(const Slic3r::Polylines &subject, const Slic3r::ExPolygons &clip)
    { return _clipper_pl_open(ctDifference, ClipperUtils::PolylinesProvider(subject), ClipperUtils::ExPolygonsProvider(clip)); }
Slic3r::Polylines diff_pl(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip)
    { return _clipper_pl_closed(ctDifference, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polylines &subject, const Slic3r::Polygon &clip)
    { return _clipper_pl_open(ctIntersection, ClipperUtils::PolylinesProvider(subject), ClipperUtils::SinglePathProvider(clip.points)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polyline &subject, const Slic3r::ExPolygon &clip)
    { return _clipper_pl_open(ctIntersection, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::ExPolygonProvider(clip)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polylines &subject, const Slic3r::ExPolygon &clip)
    { return _clipper_pl_open(ctIntersection, ClipperUtils::PolylinesProvider(subject), ClipperUtils::ExPolygonProvider(clip)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polyline &subject, const Slic3r::Polygons &clip)
    { return _clipper_pl_open(ctIntersection, ClipperUtils::SinglePathProvider(subject.points), ClipperUtils::PolygonsProvider(clip)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polylines &subject, const Slic3r::Polygons &clip)
    { return _clipper_pl_open(ctIntersection, ClipperUtils::PolylinesProvider(subject), ClipperUtils::PolygonsProvider(clip)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polylines &subject, const Slic3r::ExPolygons &clip)
    { return _clipper_pl_open(ctIntersection, ClipperUtils::PolylinesProvider(subject), ClipperUtils::ExPolygonsProvider(clip)); }
Slic3r::Polylines intersection_pl(const Slic3r::Polygons &subject, const Slic3r::Polygons &clip)
    { return _clipper_pl_closed(ctIntersection, ClipperUtils::PolygonsProvider(subject), ClipperUtils::PolygonsProvider(clip)); }

void restore_source_path_order(const Slic3r::Polyline &source, Slic3r::Polylines &fragments)
{
    const Points &src = source.points;
    if (src.size() < 2 || fragments.empty())
        return;

    std::unordered_map<Point, size_t, PointHash> source_index;
    source_index.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++ i)
        source_index.emplace(src[i], i);

    std::vector<std::pair<size_t, double>> keys(fragments.size());
    for (size_t n = 0; n < fragments.size(); ++ n) {
        Polyline    &pl    = fragments[n];
        const size_t npos  = size_t(-1);
        size_t       front = npos;
        size_t       back  = npos;
        for (const Point &pt : pl.points)
            if (auto it = source_index.find(pt); it != source_index.end()) {
                front = it->second;
                break;
            }
        for (auto i = pl.points.rbegin(); i != pl.points.rend(); ++ i)
            if (auto it = source_index.find(*i); it != source_index.end()) {
                back = it->second;
                break;
            }
        Vec2crd source_dir;
        if (front == npos) {
            double best = std::numeric_limits<double>::max();
            for (size_t i = 0; i + 1 < src.size(); ++ i)
                if (double d = Line::distance_to_squared(pl.first_point(), src[i], src[i + 1]); d < best) {
                    best  = d;
                    front = i;
                }
            back       = front;
            source_dir = src[front + 1] - src[front];
        } else
            source_dir = src[std::min(back + 1, src.size() - 1)] - src[front > 0 ? front - 1 : 0];
        if (front > back) {
            pl.reverse();
            std::swap(front, back);
        } else if (front == back &&
                   (pl.last_point() - pl.first_point()).cast<double>().dot(source_dir.cast<double>()) < 0.)
            pl.reverse();
        const Vec2crd seg = src[std::min(front + 1, src.size() - 1)] - src[front];
        keys[n] = { front, (pl.first_point() - src[front]).cast<double>().dot(seg.cast<double>()) };
    }

    std::vector<size_t> order(fragments.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::sort(order.begin(), order.end(), [&keys](size_t a, size_t b) { return keys[a] < keys[b]; });
    Polylines sorted;
    sorted.reserve(fragments.size());
    for (size_t n : order)
        sorted.emplace_back(std::move(fragments[n]));
    fragments = std::move(sorted);
}

Lines _clipper_ln(ClipType clipType, const Lines &subject, const Polygons &clip)
{
    Polylines polylines;
    polylines.reserve(subject.size());
    for (const Line &line : subject)
        polylines.emplace_back(Polyline(line.a, line.b));
    
    polylines = _clipper_pl_open(clipType, ClipperUtils::PolylinesProvider(polylines), ClipperUtils::PolygonsProvider(clip));
    
    Lines retval;
    for (Polylines::const_iterator polyline = polylines.begin(); polyline != polylines.end(); ++polyline)
        if (polyline->size() >= 2)
            retval.push_back({ polyline->front(), polyline->back() });
    return retval;
}

static void traverse_pt_outside_in(const std::vector<const C2::PolyPath64*> &nodes, bool holes, Polygons *retval)
{
    struct Loop
    {
        const C2::PolyPath64              *node;
        double                             area;
        std::vector<const C2::PolyPath64*> next;
        bool                               moved = false;
    };
    std::vector<Loop>   loops;
    std::vector<size_t> fitting, misfits;
    loops.reserve(nodes.size());
    for (const C2::PolyPath64 *node : nodes) {
        Loop &loop = loops.emplace_back(Loop{ node, C2::Area(node->Polygon()), {} });
        loop.next.reserve(node->Count());
        for (const auto &child : *node)
            loop.next.emplace_back(child.get());
        ((loop.area < 0.) == holes ? fitting : misfits).emplace_back(loops.size() - 1);
    }
    if (! misfits.empty()) {
        std::sort(fitting.begin(), fitting.end(), [&loops](size_t a, size_t b) { return std::abs(loops[a].area) < std::abs(loops[b].area); });
        std::vector<C2::Rect64> bounds(loops.size());
        for (size_t i = 0; i < loops.size(); ++ i)
            bounds[i] = C2::GetBounds(loops[i].node->Polygon());
        for (size_t misfit : misfits) {
            Loop             &loop = loops[misfit];
            const C2::Rect64 &box  = bounds[misfit];
            Polygon           inner;
            inner.points = c2_to_points(loop.node->Polygon());
            for (size_t idx : fitting) {
                const C2::Rect64 &around = bounds[idx];
                if (std::abs(loops[idx].area) <= std::abs(loop.area) || around.left - SCALED_EPSILON > box.left ||
                    around.right + SCALED_EPSILON < box.right || around.top - SCALED_EPSILON > box.top || around.bottom + SCALED_EPSILON < box.bottom)
                    continue;
                Polygon outer;
                outer.points = c2_to_points(loops[idx].node->Polygon());
                if (path_encloses(outer, inner)) {
                    loops[idx].next.emplace_back(loop.node);
                    loop.moved = true;
                    break;
                }
            }
        }
    }

    std::vector<size_t> staying;
    Points              ordering_points;
    for (size_t i = 0; i < loops.size(); ++ i)
        if (! loops[i].moved) {
            staying.emplace_back(i);
            ordering_points.emplace_back(loops[i].node->Polygon().front().x, loops[i].node->Polygon().front().y);
        }
    for (size_t idx : chain_points(ordering_points)) {
        const Loop &loop = loops[staying[idx]];
        retval->emplace_back().points = c2_to_points(loop.node->Polygon());
        if (loop.area < 0.)
            retval->back().reverse();
        traverse_pt_outside_in(loop.next, loop.area > 0., retval);
    }
}

Polygons union_pt_chained_outside_in(const Polygons &subject)
{
    if (subject.empty())
        return {};
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::PolygonsProvider(subject));
    C2::PolyTree64 tree;
    if (! clipper.ExecuteReuse(C2::ClipType::Union, C2::FillRule::EvenOdd, tree))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    std::vector<const C2::PolyPath64*> top_level;
    top_level.reserve(tree.Count());
    for (const auto &node : tree)
        top_level.emplace_back(node.get());
    Polygons retval;
    traverse_pt_outside_in(top_level, false, &retval);
    return retval;
}

Polygons simplify_polygons(const Polygons &subject)
{
    if (subject.empty())
        return {};
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::PolygonsProvider(subject));
    Polygons out;
    if (! scoped.execute_polygons(C2::ClipType::Union, C2::FillRule::NonZero, out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    return out;
}

ExPolygons simplify_polygons_ex(const Polygons &subject)
{
    if (subject.empty())
        return {};
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::PolygonsProvider(subject));
    C2::PolyTree64 out;
    if (! clipper.ExecuteReuse(C2::ClipType::Union, C2::FillRule::NonZero, out))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    return c2_to_expolygons(out);
}

Polygons top_level_islands(const Slic3r::Polygons &polygons)
{
    if (polygons.empty())
        return {};
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::PolygonsProvider(polygons));
    C2::PolyTree64 tree;
    if (! clipper.ExecuteReuse(C2::ClipType::Union, C2::FillRule::EvenOdd, tree))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    Polygons out;
    out.reserve(tree.Count());
    for (const auto &island : tree)
        out.emplace_back().points = c2_to_points(island->Polygon());
    return out;
}

ExPolygons top_level_expolygons(const ExPolygons &expolygons, ExPolygons *nested)
{
    if (expolygons.empty())
        return {};
    ScopedClipper64 scoped;
    C2::Clipper64  &clipper = scoped.get();
    clipper.PreserveCollinear(false);
    scoped.add_subject(ClipperUtils::ExPolygonsProvider(expolygons));
    C2::PolyTree64 tree;
    if (! clipper.ExecuteReuse(C2::ClipType::Union, C2::FillRule::EvenOdd, tree))
        throw Slic3r::RuntimeError("Clipper2 polygon clipping failed.");
    ExPolygons out;
    out.reserve(tree.Count());
    const size_t                   first_nested = nested ? nested->size() : 0;
    std::vector<const C2::Path64*> stray_holes;
    for (const auto &outer : tree) {
        ExPolygon &expoly = out.emplace_back();
        expoly.contour.points = c2_to_points(outer->Polygon());
        for (const auto &hole : *outer) {
            expoly.holes.emplace_back().points = c2_to_points(hole->Polygon());
            if (nested)
                for (const auto &island : *hole)
                    c2_append_expolygons(*island, *nested, stray_holes);
        }
    }
    if (nested)
        c2_attach_stray_holes(*nested, first_nested, stray_holes);
    return out;
}

Points mittered_offset_path_scaled(const Points &contour, const std::vector<float> &deltas, double miter_limit)
{
	assert(contour.size() == deltas.size());

#ifndef NDEBUG
	bool positive = false;
	bool negative = false;
	for (float delta : deltas)
		if (delta < 0.f)
			negative = true;
		else if (delta > 0.f)
			positive = true;
	assert(! (negative && positive));
#endif

	Points out;

	if (deltas.size() > 2)
	{
		out.reserve(contour.size() * 2);

		miter_limit = (miter_limit > 2.) ? 2. / (miter_limit * miter_limit) : 0.5;
		
		auto   perp = [](const Vec2d &v) -> Vec2d { return Vec2d(v.y(), - v.x()); };

		auto   add_offset_point = [&out](Vec2d pt) {
            pt += Vec2d(0.5 - (pt.x() < 0), 0.5 - (pt.y() < 0));
			out.emplace_back(coord_t(pt.x()), coord_t(pt.y()));
		};

		double lmin  = *std::max_element(deltas.begin(), deltas.end()) * ClipperOffsetShortestEdgeFactor;
		double l2min = lmin * lmin;
		const double sin_min_parallel = 1.;

		Vec2d  pt     = contour.front().cast<double>();
		size_t iprev  = contour.size() - 1;
		Vec2d  ptprev;
		for (; iprev > 0; -- iprev) {
			ptprev = contour[iprev].cast<double>();
			if ((ptprev - pt).squaredNorm() > l2min)
				break;
		}

		if (iprev != 0) {
			size_t ilast = iprev;
			Vec2d nprev = perp(pt - ptprev).normalized();
			for (size_t i = 0; ; ) {
				size_t j = i + 1;
				Vec2d ptnext;
				for (; j <= ilast; ++ j) {
					ptnext = contour[j].cast<double>();
					double l2 = (ptnext - pt).squaredNorm();
					if (l2 > l2min)
						break;
				}
				if (j > ilast) {
					assert(i <= ilast);
					i = ilast;
					ptnext = contour.front().cast<double>();
				}

				Vec2d nnext  = perp(ptnext - pt).normalized();

				double delta  = deltas[i];
				double sin_a  = std::clamp(cross2(nprev, nnext), -1., 1.);
				double convex = sin_a * delta;
				if (convex <= - sin_min_parallel) {
					add_offset_point(pt + nprev * delta);
					add_offset_point(pt);
					add_offset_point(pt + nnext * delta);
				} else {
					double dot = nprev.dot(nnext);
					if (convex < sin_min_parallel && dot > 0.) {
						add_offset_point((nprev.dot(nnext) > 0.) ? (pt + nprev * delta) : pt);
					} else {
						double r = 1. + dot;
					  	if (r >= miter_limit)
							add_offset_point(pt + (nprev + nnext) * (delta / r));
					  	else {
							double dx = std::tan(std::atan2(sin_a, dot) / 4.);
							Vec2d  newpt1 = pt + (nprev - perp(nprev) * dx) * delta;
							Vec2d  newpt2 = pt + (nnext + perp(nnext) * dx) * delta;
#ifndef NDEBUG
							Vec2d vedge = 0.5 * (newpt1 + newpt2) - pt;
							double dist_norm = vedge.norm();
							assert(std::abs(dist_norm - std::abs(delta)) < SCALED_EPSILON);
#endif
							add_offset_point(newpt1);
							add_offset_point(newpt2);
					  	}
					}
				}

				if (i == ilast)
					break;

				ptprev = pt;
				nprev  = nnext;
				pt     = ptnext;
				i = j;
			}
		}
	}

	return out;
}

template<class TOut>
static void variable_offset(const ExPolygon &expoly, const std::vector<std::vector<float>> &deltas, double miter_limit, TOut &out)
{
	auto unite = [](const Points &raw, C2::FillRule fill) {
		C2::Paths64 united;
		if (! raw.empty())
			c2_clip(C2::ClipType::Union, to_paths64(ClipperUtils::SinglePathProvider(raw)), {}, fill, united);
		return united;
	};

	C2::Paths64 contours = unite(mittered_offset_path_scaled(expoly.contour.points, deltas.front(), miter_limit), C2::FillRule::Positive);
#ifndef NDEBUG
	for (auto &c : contours)
		assert(C2::Area(c) > 0.);
#endif
	C2::Paths64 holes;
	holes.reserve(expoly.holes.size());
	for (const Polygon& hole : expoly.holes)
		append(holes, unite(mittered_offset_path_scaled(hole.points, deltas[1 + &hole - expoly.holes.data()], miter_limit), C2::FillRule::Negative));
#ifndef NDEBUG
	for (auto &c : holes)
		assert(C2::Area(c) > 0.);
#endif
	c2_clip(C2::ClipType::Difference, contours, holes, C2::FillRule::NonZero, out);
}

Polygons variable_offset_inner(const ExPolygon &expoly, const std::vector<std::vector<float>> &deltas, double miter_limit)
{
#ifndef NDEBUG
	for (const std::vector<float> &ds : deltas)
		for (float delta : ds)
			assert(delta <= 0.);
	assert(expoly.holes.size() + 1 == deltas.size());
#endif

	C2::Paths64 out;
	variable_offset(expoly, deltas, miter_limit, out);
	return c2_to_polygons(out);
}

Polygons variable_offset_outer(const ExPolygon &expoly, const std::vector<std::vector<float>> &deltas, double miter_limit)
{
#ifndef NDEBUG
	for (const std::vector<float>& ds : deltas)
		for (float delta : ds)
			assert(delta >= 0.);
	assert(expoly.holes.size() + 1 == deltas.size());
#endif

	C2::Paths64 out;
	variable_offset(expoly, deltas, miter_limit, out);
	return c2_to_polygons(out);
}

ExPolygons variable_offset_outer_ex(const ExPolygon &expoly, const std::vector<std::vector<float>> &deltas, double miter_limit)
{
#ifndef NDEBUG
	for (const std::vector<float>& ds : deltas)
		for (float delta : ds)
			assert(delta >= 0.);
	assert(expoly.holes.size() + 1 == deltas.size());
#endif

	C2::PolyTree64 out;
	variable_offset(expoly, deltas, miter_limit, out);
	return c2_to_expolygons(out);
}

ExPolygons variable_offset_inner_ex(const ExPolygon &expoly, const std::vector<std::vector<float>> &deltas, double miter_limit)
{
#ifndef NDEBUG
	for (const std::vector<float>& ds : deltas)
		for (float delta : ds)
			assert(delta <= 0.);
	assert(expoly.holes.size() + 1 == deltas.size());
#endif

	C2::PolyTree64 out;
	variable_offset(expoly, deltas, miter_limit, out);
	return c2_to_expolygons(out);
}

Pointfs make_counter_clockwise(const Pointfs& pointfs)
{
    Pointfs ps = pointfs;
    if (Polygon::new_scale(pointfs).is_clockwise()) {
        std::reverse(ps.begin(), ps.end());
    }

    return ps;
}

}
