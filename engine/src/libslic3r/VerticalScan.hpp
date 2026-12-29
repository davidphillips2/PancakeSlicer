#ifndef slic3r_VerticalScan_hpp_
#define slic3r_VerticalScan_hpp_

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "AABBTreeLines.hpp"
#include "Line.hpp"
#include "Point.hpp"

namespace Slic3r {

class VerticalScan
{
public:
    VerticalScan(Lines &&lines, const Lines &scan_lines) : m_lines(std::move(lines)), m_first(scan_lines.size() + 1, 0), m_plain(scan_lines.size(), 1)
    {
        if (scan_lines.empty())
            return;
        const double origin = double(scan_lines.front().a.x());
        const double span   = double(scan_lines.back().a.x()) - origin;
        const double scale  = span > 0. ? double(scan_lines.size() - 1) / span : 0.;
        const auto   x_of   = [&scan_lines](size_t i) { return scan_lines[i].a.x(); };
        const auto   first_from = [&](coord_t x) {
            const double guess = std::clamp((double(x) - origin) * scale, 0., double(scan_lines.size()));
            size_t       i     = size_t(guess);
            while (i > 0 && x_of(i - 1) >= x)
                -- i;
            while (i < scan_lines.size() && x_of(i) < x)
                ++ i;
            return i;
        };
        struct Crossing { uint32_t scan; Hit hit; };
        std::vector<Crossing> crossings;
        for (const Line &line : m_lines) {
            const auto [x_min, x_max] = std::minmax(line.a.x(), line.b.x());
            const auto [y_min, y_max] = std::minmax(line.a.y(), line.b.y());
            for (size_t i = first_from(x_min); i < scan_lines.size() && x_of(i) <= x_max; ++ i) {
                const Line &scan    = scan_lines[i];
                const bool  reached = m_lines.size() == 1 || (y_max >= scan.a.y() && y_min <= scan.b.y());
                Point       point;
                if (reached && line_alg::intersection(scan, line, &point)) {
                    crossings.push_back({ uint32_t(i), { point, x_of(i) < x_max } });
                    ++ m_first[i + 1];
                    if (double(y_max - y_min) > max_steepness * double(x_max - x_min))
                        m_plain[i] = 0;
                } else
                    m_plain[i] = 0;
            }
        }
        for (size_t i = 1; i < m_first.size(); ++ i)
            m_first[i] += m_first[i - 1];
        m_hits.resize(crossings.size());
        std::vector<size_t> next(m_first.begin(), m_first.end() - 1);
        for (const Crossing &crossing : crossings)
            m_hits[next[crossing.scan] ++] = crossing.hit;
        for (size_t i = 0; i < scan_lines.size(); ++ i)
            std::sort(m_hits.begin() + m_first[i], m_hits.begin() + m_first[i + 1], [](const Hit &l, const Hit &r) { return l.point.y() < r.point.y(); });
    }

    size_t       size(size_t scan) const { return m_first[scan + 1] - m_first[scan]; }
    const Point &point(size_t scan, size_t hit) const { return m_hits[m_first[scan] + hit].point; }

    std::vector<char> inside_after(size_t scan, coord_t shortest = -1)
    {
        std::vector<char> inside(size(scan) > 1 ? size(scan) - 1 : 0, 0);
        bool odd = false;
        for (size_t hit = 0; hit < inside.size(); ++ hit) {
            odd ^= m_hits[m_first[scan] + hit].counts;
            const Point &low = point(scan, hit), &high = point(scan, hit + 1);
            if (high.y() - low.y() <= shortest)
                continue;
            if (m_plain[scan] && high.y() - low.y() >= min_gap)
                inside[hit] = odd;
            else {
                if (! m_tree)
                    m_tree = std::make_unique<AABBTreeLines::LinesDistancer<Line>>(m_lines);
                inside[hit] = m_tree->outside((low + high) / 2) < 0;
            }
        }
        return inside;
    }

private:
    struct Hit { Point point; bool counts; };
    static constexpr double  max_steepness = 1e6;
    static constexpr coord_t min_gap       = 8;

    Lines                                                m_lines;
    std::vector<size_t>                                  m_first;
    std::vector<char>                                    m_plain;
    std::vector<Hit>                                     m_hits;
    std::unique_ptr<AABBTreeLines::LinesDistancer<Line>> m_tree;
};

}

#endif
