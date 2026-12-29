#include "FillOneStroke.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "../ClipperUtils.hpp"
#include "../ExtrusionEntityCollection.hpp"
#include "../Surface.hpp"

namespace Slic3r {

namespace {

Polygons inside_near(const Polygons &shape, const ExPolygon &area)
{
    return shape.empty() ? Polygons() : intersection(shape, ClipperUtils::clip_clipper_polygons_with_subject_bbox(area, get_extents(shape).inflated(SCALED_EPSILON)));
}

constexpr double RowLean  = 0.36397;
constexpr double LegSlope = 1.7320508;

struct Rows
{
    double line, pitch, period, rise, base;

    Rows(double line, double density, double z) : line(line), pitch(3. * line / density)
    {
        for (int i = 0; i < 30; ++i) {
            measure();
            pitch = line / density * (1. + 2. * (line + std::hypot(rise, 0.5 * period - line)) / period);
        }
        measure();
        base = z * RowLean;
    }
    void measure()
    {
        rise   = pitch - 2. * line;
        period = 2. * (line + rise / LegSlope);
    }
    double y(int row) const { return base + row * pitch; }
    double crest(int row, int i) const { return (i + (row & 1 ? 1. : 0.5)) * period; }
    int    row_at(double y) const { return int(std::floor((y - base + 0.5 * line) / pitch)); }

    Polygon outline(int row, double x0, double x1) const
    {
        const double y0 = y(row), low = y0 + line, high = low + rise;
        const int    first = int(std::floor((x0 - crest(row, 0)) / period)) - 1, last = int(std::ceil((x1 - crest(row, 0)) / period)) + 1;
        Polygon      out;
        out.points.emplace_back(coord_t(crest(row, first)), coord_t(y0));
        out.points.emplace_back(coord_t(crest(row, last)), coord_t(y0));
        for (int i = last; i >= first; --i) {
            const double x = crest(row, i);
            if (i < last)
                out.points.emplace_back(coord_t(x + 0.5 * (period - line)), coord_t(low));
            if (i < last)
                out.points.emplace_back(coord_t(x + 0.5 * line), coord_t(high));
            else
                out.points.emplace_back(coord_t(x), coord_t(high));
            if (i > first) {
                out.points.emplace_back(coord_t(x - 0.5 * line), coord_t(high));
                out.points.emplace_back(coord_t(x - 0.5 * (period - line)), coord_t(low));
            } else
                out.points.emplace_back(coord_t(x), coord_t(high));
        }
        return out;
    }
};

struct Piece
{
    Polygon     outline;
    BoundingBox box;
    int         row;
    int         parent;
};

int root(std::vector<Piece> &pieces, int i)
{
    while (pieces[i].parent != i)
        i = pieces[i].parent = pieces[pieces[i].parent].parent;
    return i;
}

Polygon rectangle(double x0, double y0, double x1, double y1)
{
    return Polygon({ Point(coord_t(x0), coord_t(y0)), Point(coord_t(x1), coord_t(y0)), Point(coord_t(x1), coord_t(y1)), Point(coord_t(x0), coord_t(y1)) });
}

int piece_at(const std::vector<Piece> &pieces, size_t begin, size_t end, const Point &p)
{
    for (size_t i = begin; i < end; ++i)
        if (pieces[i].box.contains(p) && pieces[i].outline.contains(p))
            return int(i);
    return -1;
}

ExPolygon link_holes(const ExPolygon &area, double line, std::vector<Piece> &pieces, Polygons &links, Polygons &cuts)
{
    struct Contact { double length; int piece; Polyline run; };
    const double snap = scale_(0.003);
    ExPolygon    inside(area.contour);
    for (const Polygon &hole : area.holes) {
        const BoundingBox    box = hole.bounding_box();
        std::vector<Contact> contacts;
        for (size_t i = 0; i < pieces.size(); ++i)
            if (box.overlap(pieces[i].box))
                for (Polyline &run : intersection_pl(Polygons{ hole }, expand(pieces[i].outline, float(snap))))
                    if (const double length = run.length(); length > 2. * snap)
                        contacts.push_back({ length, int(i), std::move(run) });
        std::stable_sort(contacts.begin(), contacts.end(), [](const Contact &a, const Contact &b) { return a.length > b.length; });
        std::vector<int> joined;
        Polylines        loose;
        for (Contact &contact : contacts) {
            const int group = root(pieces, contact.piece);
            if (std::find(joined.begin(), joined.end(), group) == joined.end())
                joined.emplace_back(group);
            else
                loose.emplace_back(std::move(contact.run));
        }
        if (joined.size() < 6 || 5 * loose.size() > joined.size()) {
            inside.holes.emplace_back(hole);
            continue;
        }
        for (int group : joined)
            pieces[group].parent = joined.front();
        Polygon plug = hole;
        plug.make_counter_clockwise();
        append(links, expand(plug, float(snap)));
        append(cuts, inside_near(offset(loose, float(line), jtMiter, 3., etOpenSquare), area));
    }
    return inside;
}

void link_crests(const ExPolygon &area, const Rows &rows, bool odd_layer, std::vector<Piece> &pieces, Polygons &links)
{
    for (size_t begin = 0, middle = 0, end = 0; begin < pieces.size(); begin = middle) {
        const int row = pieces[begin].row;
        for (middle = begin; middle < pieces.size() && pieces[middle].row == row;)
            ++middle;
        for (end = middle; end < pieces.size() && pieces[end].row == row + 1;)
            ++end;
        if (middle == end)
            continue;
        BoundingBox box = pieces[begin].box;
        for (size_t i = begin; i < middle; ++i)
            box.merge(pieces[i].box);
        const int first = int(std::floor((box.min.x() - rows.crest(row, 0)) / rows.period));
        const int last  = int(std::ceil((box.max.x() - rows.crest(row, 0)) / rows.period));
        std::vector<std::pair<double, int>> order;
        for (int i = first; i <= last; ++i) {
            const double key = i * 0.61803398875 + row * 0.35 + (odd_layer ? 0.5 : 0.);
            order.emplace_back(key - std::floor(key), i);
        }
        std::sort(order.begin(), order.end());
        const double top = rows.y(row + 1);
        for (const auto &[key, i] : order) {
            const int joined = root(pieces, int(begin));
            bool      done   = true;
            for (size_t k = begin; k < end && done; ++k)
                done = root(pieces, int(k)) == joined;
            if (done)
                break;
            const double x     = rows.crest(row, i);
            const int    below = piece_at(pieces, begin, middle, Point(coord_t(x), coord_t(top - 1.5 * rows.line)));
            const int    above = below < 0 ? -1 : piece_at(pieces, middle, end, Point(coord_t(x), coord_t(top + 0.5 * rows.line)));
            if (above < 0 || root(pieces, below) == root(pieces, above))
                continue;
            const Polygon link = rectangle(x - 0.5 * rows.line, top - 1.1 * rows.line, x + 0.5 * rows.line, top + 0.1 * rows.line);
            const Polygon room = rectangle(x - 1.5 * rows.line, top - 1.1 * rows.line, x + 1.5 * rows.line, top + 0.1 * rows.line);
            if (!std::all_of(room.points.begin(), room.points.end(), [&area](const Point &p) { return area.contains(p); }))
                continue;
            pieces[root(pieces, below)].parent = root(pieces, above);
            links.emplace_back(link);
        }
    }
}

bool one_loop(const ExPolygons &shape, double line)
{
    return shape.size() == 1 && std::all_of(shape.front().holes.begin(), shape.front().holes.end(),
                                            [line](const Polygon &hole) { return std::abs(hole.area()) < line * line; });
}

void link_walls(const ExPolygon &area, double line, std::vector<Piece> &loops)
{
    if (loops.size() < 2)
        return;
    const double snap = scale_(0.003);
    Polygons     outlines;
    for (const Piece &loop : loops)
        outlines.emplace_back(loop.outline);

    Polylines gaps = diff_pl(to_polygons(area), expand(outlines, float(snap)));
    gaps.erase(std::remove_if(gaps.begin(), gaps.end(), [](const Polyline &gap) { return gap.points.front() == gap.points.back(); }), gaps.end());

    using Links = std::vector<std::pair<double, Polyline>>;
    auto add_ends = [](Links &links, const Polyline &gap, double spare, double length) {
        links.emplace_back(length, gap);
        links.back().second.clip_end(spare);
        links.emplace_back(length, gap);
        links.back().second.clip_start(spare);
    };
    auto join = [&](const Polyline &link) {
        const Polygons strip = inside_near(offset(link, float(line), jtMiter, 3., etOpenSquare), area);
        if (strip.empty())
            return;
        const BoundingBox box = get_extents(strip).inflated(coord_t(line));
        std::vector<std::pair<size_t, Polygons>> close;
        Polygons                                 taken;
        for (size_t i = 0; i < loops.size(); ++i)
            if (box.overlap(loops[i].box))
                if (Polygons part = ClipperUtils::clip_clipper_polygons_with_subject_bbox(Polygons{ loops[i].outline }, box); !part.empty()) {
                    append(taken, part);
                    close.emplace_back(i, std::move(part));
                }
        if (close.size() < 2)
            return;
        ExPolygons patches = diff_ex(strip, taken);
        std::sort(patches.begin(), patches.end(), [](const ExPolygon &a, const ExPolygon &b) { return a.area() < b.area(); });
        for (const ExPolygon &patch : patches) {
            Polygons            joined = offset(patch, float(snap));
            std::vector<size_t> used;
            for (const auto &[i, part] : close)
                if (!intersection(joined, part).empty())
                    used.emplace_back(i);
            if (used.size() < 2)
                continue;
            for (size_t i : used)
                joined.emplace_back(loops[i].outline);
            ExPolygons shape = closing_ex(joined, float(0.2 * line));
            if (!one_loop(shape, line))
                shape = union_ex(joined);
            if (!one_loop(shape, line))
                continue;
            Piece &merged  = loops[used.front()];
            merged.outline = std::move(shape.front().contour);
            merged.box     = merged.outline.bounding_box();
            for (size_t i = used.size(); i-- > 1;)
                loops.erase(loops.begin() + used[i]);
            return;
        }
    };
    auto join_shortest_first = [&](Links &links) {
        std::sort(links.begin(), links.end(), [](const auto &a, const auto &b) {
            const Point &p = a.second.points.front(), &q = b.second.points.front();
            return a.first != b.first ? a.first < b.first : p.x() != q.x() ? p.x() < q.x() : p.y() < q.y();
        });
        for (const auto &link : links) {
            if (loops.size() == 1)
                return;
            join(link.second);
        }
    };

    Links links;
    for (const Polyline &gap : gaps) {
        const double length = gap.length();
        links.emplace_back(length, gap);
        if (length > 3. * line)
            add_ends(links, gap, length - 1.5 * line, 1.5 * line);
    }
    join_shortest_first(links);
    if (loops.size() == 1)
        return;
    links.clear();
    for (const Polyline &gap : gaps)
        for (double length = gap.length(), reach = 2.5 * line; reach < length; reach += line)
            add_ends(links, gap, length - reach, reach);
    join_shortest_first(links);
}

}

void FillOneStroke::_fill_surface_single(const FillParams &params, unsigned int, const std::pair<float, Point> &, ExPolygon expolygon, Polylines &polylines_out)
{
    const double line = scale_(this->spacing);
    const Rows   rows(line, std::clamp(double(params.density), 0.01, 1.), scale_(this->z));
    expolygon.rotate(-this->angle);

    for (const ExPolygon &area : opening_ex(ExPolygons{ expolygon }, float(0.3 * line))) {
        const BoundingBox box = get_extents(area);
        Polygons          strips;
        for (int row = rows.row_at(box.min.y()) - 1; row <= rows.row_at(box.max.y()) + 1; ++row)
            strips.emplace_back(rows.outline(row, box.min.x() - rows.period, box.max.x() + rows.period));

        std::vector<Piece> pieces;
        for (ExPolygon &ex : opening_ex(intersection_ex(strips, ExPolygons{ area }), float(0.4 * line)))
            pieces.push_back({ std::move(ex.contour), {}, 0, 0 });
        if (pieces.empty())
            continue;
        for (Piece &piece : pieces) {
            piece.box = piece.outline.bounding_box();
            piece.row = rows.row_at(piece.box.min.y() + 0.1 * line);
        }
        std::sort(pieces.begin(), pieces.end(), [](const Piece &a, const Piece &b) {
            return a.row != b.row ? a.row < b.row : a.box.min.x() != b.box.min.x() ? a.box.min.x() < b.box.min.x() : a.box.min.y() < b.box.min.y();
        });
        for (size_t i = 0; i < pieces.size(); ++i)
            pieces[i].parent = int(i);

        Polygons        links, cuts;
        link_crests(area, rows, this->layer_id % 2 == 1, pieces, links);
        const ExPolygon inside = link_holes(area, line, pieces, links, cuts);
        for (Piece &piece : pieces)
            links.emplace_back(std::move(piece.outline));
        pieces.clear();
        for (ExPolygon &ex : diff_ex(links, cuts)) {
            if (ex.contour.area() < line * line)
                continue;
            pieces.push_back({ std::move(ex.contour), {}, 0, 0 });
            pieces.back().box = pieces.back().outline.bounding_box();
        }
        link_walls(inside, line, pieces);

        links.clear();
        for (Piece &piece : pieces)
            links.emplace_back(std::move(piece.outline));
        for (const ExPolygon &ex : intersection_ex(links, ExPolygons{ inside })) {
            Polyline loop = to_polyline(ex.contour);
            loop.rotate(this->angle);
            polylines_out.emplace_back(std::move(loop));
        }
    }
}

void FillOneStroke::fill_surface_extrusion(const Surface *surface, const FillParams &params, ExtrusionEntitiesPtr &out)
{
    Polylines loops = this->fill_surface(surface, params);
    if (loops.empty())
        return;
    const Flow flow = params.using_internal_flow ? params.flow : params.flow.with_spacing(this->spacing);
    auto      *all  = new ExtrusionEntityCollection();
    out.push_back(all);
    for (Polyline &loop : loops) {
        ExtrusionPath path(params.extrusion_role, flow.mm3_per_mm(), flow.width(), params.flow.height());
        path.polyline = Polyline3(loop);
        all->entities.push_back(new ExtrusionLoop(std::move(path)));
    }
}

}
