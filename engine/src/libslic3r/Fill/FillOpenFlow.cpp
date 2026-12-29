#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>
#include <vector>

#include "libslic3r/libslic3r.h"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Polyline.hpp"
#include "FillBase.hpp"
#include "FillOpenFlow.hpp"

namespace Slic3r {

using Spans = std::vector<std::pair<double, double>>;

static std::map<int, std::vector<Spans>> cut_rows(const ExPolygon &region, const double pitch, const std::vector<double> &shifts)
{
    std::map<int, std::vector<std::vector<double>>> hits;
    for (size_t c = 0; c < region.num_contours(); ++c)
        for (const Line &edge : region.contour_or_hole(c).lines()) {
            const Vec2d  a = edge.a.cast<double>(), b = edge.b.cast<double>();
            const double lo = std::min(a.y(), b.y()), hi = std::max(a.y(), b.y());
            for (size_t n = 0; n < shifts.size(); ++n)
                for (int r = int(std::ceil((lo - shifts[n]) / pitch)); r * pitch + shifts[n] < hi; ++r) {
                    auto &row = hits[r];
                    row.resize(shifts.size());
                    row[n].push_back(a.x() + (b.x() - a.x()) * (r * pitch + shifts[n] - a.y()) / (b.y() - a.y()));
                }
        }
    std::map<int, std::vector<Spans>> rows;
    for (auto &[r, lines] : hits)
        for (std::vector<double> &xs : lines) {
            std::sort(xs.begin(), xs.end());
            Spans &spans = rows[r].emplace_back();
            for (size_t i = 0; i + 1 < xs.size(); i += 2) spans.emplace_back(xs[i], xs[i + 1]);
        }
    return rows;
}

static Spans common_spans(const std::vector<Spans> &lines)
{
    Spans out = lines.front();
    for (size_t n = 1; n < lines.size(); ++n) {
        Spans both;
        for (size_t i = 0, j = 0; i < out.size() && j < lines[n].size(); out[i].second < lines[n][j].second ? ++i : ++j) {
            const double from = std::max(out[i].first, lines[n][j].first), to = std::min(out[i].second, lines[n][j].second);
            if (from < to) both.emplace_back(from, to);
        }
        out = std::move(both);
    }
    return out;
}

static std::pair<double, double> span_at(const Spans &spans, const double from, const double to)
{
    for (const auto &span : spans)
        if (span.first <= from && to <= span.second) return span;
    return {from, to};
}

void FillOpenFlow::_fill_surface_single(
    const FillParams &params, unsigned int thickness_layers, const std::pair<float, Point> &direction, ExPolygon expolygon, Polylines &polylines_out)
{
    constexpr int crossings = 3;
    const double  slant     = std::sin(PI / 3.);
    const double  density   = params.density;
    const double  ratio     = (crossings - 1 + std::sqrt((crossings - 1) * (crossings - 1) + 4. * crossings * density * slant)) / (2. * crossings * density);
    const double  width     = scale_(this->spacing);
    const double  min_space = std::max(scale_(1.5), 2. * width);
    const int     beads     = std::max(density < 0.08 ? 2 : 3, int(std::min(8., std::ceil(min_space / (width * std::max(ratio - 1., 0.01))))));
    const double  thick     = beads * width;
    const double  pitch     = std::max(thick * ratio, thick + 0.5 * width);
    const double  step      = pitch / slant;
    const int     turn      = int(std::floor(this->z / std::clamp(0.8 * unscaled(pitch), 1., 6.) + EPSILON));
    const float   angle     = float(this->angle + (turn % 3) * PI / 3.);

    std::vector<double> shifts{0., -0.5 * thick - 1.5 * width, 0.5 * thick + 1.5 * width};
    for (int n = 0; n < beads; ++n) shifts.push_back((n - 0.5 * (beads - 1)) * width);

    expolygon.rotate(-angle);

    Polylines logs;
    for (const auto &[r, lines] : cut_rows(expolygon, pitch, shifts)) {
        const double offset = (r & 1) * 0.5 * step;
        const int    skip   = ((r + turn / 3) % crossings + crossings) % crossings;
        const Spans  clear  = common_spans(lines);
        for (size_t i = 0; i < clear.size(); ++i) {
            const double from   = clear[i].first;
            const double to     = clear[i].second;
            const double before = i == 0 ? std::numeric_limits<double>::lowest() : 0.5 * (clear[i - 1].second + from) + width;
            const double after  = i + 1 == clear.size() ? std::numeric_limits<double>::max() : 0.5 * (to + clear[i + 1].first) - width;
            auto [near_x, far_x] = span_at(lines[0], from, to);
            near_x = std::max(near_x, before);
            far_x  = std::min(far_x, after);
            for (int k = crossings * int(std::floor((near_x - offset) / (crossings * step))) - crossings + skip; k * step + offset < far_x; k += crossings) {
                double first = k * step + offset, last = first + (crossings - 1) * step;
                while (first < near_x && first < last) first += step;
                while (last > far_x && last > first) last -= step;
                if (last < near_x || last > far_x) continue;
                bool wall_a = first - step < near_x, wall_b = last + step > far_x;
                if (wall_a && wall_b) {
                    const auto opening = [&] { return std::max(first - from, to - last) - 0.5 * thick; };
                    if (opening() < min_space) std::swap(first, last);
                    if (opening() < min_space) continue;
                    wall_a = first - from < to - last;
                    wall_b = !wall_a;
                    if (first > last) first = last = wall_a ? last : first;
                }
                const double a = first - 0.5 * thick, b = last + 0.5 * thick;
                if (b < from + width || a > to - width) continue;
                Polyline log;
                for (int n = 0; n < beads; ++n) {
                    const auto  [lo, hi] = span_at(lines[n + 3], from, to);
                    const coord_t y      = coord_t(std::round(r * pitch + shifts[n + 3]));
                    const Point   start(coord_t(std::round(wall_a ? std::max({lo, before, std::min(a, from) - thick}) : a + 0.5 * width)), y);
                    const Point   end(coord_t(std::round(wall_b ? std::min({hi, after, std::max(b, to) + thick}) : b - 0.5 * width)), y);
                    log.points.emplace_back(n & 1 ? end : start);
                    log.points.emplace_back(n & 1 ? start : end);
                }
                logs.emplace_back(std::move(log));
            }
        }
    }

    const auto leftover = [&](const Polygons &plastic) {
        ExPolygons rest = diff_ex(expolygon, plastic);
        rest.erase(std::remove_if(rest.begin(), rest.end(), [&](const ExPolygon &e) { return e.area() < 4. * width * width; }), rest.end());
        return rest;
    };
    const float grow = float(0.75 * width);
    if (leftover(offset(logs, grow)).size() > 1)
        logs.erase(std::remove_if(logs.begin(), logs.end(), [&](const Polyline &log) {
            const ExPolygons rest = leftover(offset(log, grow));
            return rest.size() > 1 || (rest.size() == 1 && rest.front().holes.size() < expolygon.holes.size());
        }), logs.end());

    for (Polyline &log : logs) log.rotate(angle);
    append(polylines_out, std::move(logs));
}

}
