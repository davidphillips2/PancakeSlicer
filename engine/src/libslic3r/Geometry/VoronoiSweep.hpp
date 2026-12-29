// Copyright Andrii Sydorchuk 2010-2012.
// Distributed under the Boost Software License, Version 1.0.

#ifndef slic3r_Geometry_VoronoiSweep_hpp_
#define slic3r_Geometry_VoronoiSweep_hpp_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <queue>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef PANCAKE_X86_ASM
#include <sys/mman.h>
#include "libslic3r/asm/Dispatch.hpp"
#include "libslic3r/asm/asmvoronoi.h"
#endif
#include "VoronoiSketch.hpp"
#include "VoronoiTraits.hpp"

namespace Slic3r::Geometry {

class NodePool
{
public:
    NodePool() = default;
    NodePool(const NodePool&) = delete;
    NodePool& operator=(const NodePool&) = delete;

    void* take(size_t size)
    {
        if (m_size == 0)
            m_size = std::max(size, sizeof(Free));
        if (size > m_size)
            return ::operator new(size);
        if (m_free != nullptr)
            return std::exchange(m_free, m_free->next);
        if (m_left == 0) {
            m_left = m_blocks.empty() ? 32 : 512;
            m_next = static_cast<std::byte*>(::operator new(m_left * m_size));
            m_blocks.emplace_back(m_next);
        }
        --m_left;
        return std::exchange(m_next, m_next + m_size);
    }

    void give(void *node, size_t size)
    {
        if (size > m_size)
            ::operator delete(node);
        else
            m_free = new (node) Free{ m_free };
    }

private:
    struct Free { Free *next; };
    struct Release { void operator()(std::byte *block) const { ::operator delete(block); } };

    std::vector<std::unique_ptr<std::byte, Release>> m_blocks;
    std::byte                                       *m_next = nullptr;
    Free                                            *m_free = nullptr;
    size_t                                           m_size = 0, m_left = 0;
};

class SweepSites
{
public:
    using Ref = uint32_t;

    static size_t index(Ref ref) { return ref >> 2; }
    static bool   is_segment(Ref ref) { return (ref & 2) != 0; }
    static bool   is_inverse(Ref ref) { return (ref & 1) != 0; }
    static Ref    inverse(Ref ref) { return ref ^ 1; }
    static double side(Ref ref) { return is_inverse(ref) ? -1. : 1.; }

    void assign(const std::vector<VoronoiSite> &sites)
    {
        m_table.clear();
        m_table.reserve(sites.size());
        for (const VoronoiSite &site : sites)
            m_table.push_back(sweep_site(site.x0(), site.y0(), site.x1(), site.y1()));
    }

    Ref              ref(size_t index) const { return Ref(index << 2) | (m_table[index].dx != 0 || m_table[index].dy != 0 ? 2 : 0); }
    const SweepSite& operator[](Ref ref) const { return m_table[index(ref)]; }
    bool             is_vertical(Ref ref) const { return (*this)[ref].dx == 0; }

    int32_t start_y(Ref ref) const { return is_inverse(ref) ? (*this)[ref].y + (*this)[ref].dy : (*this)[ref].y; }
    int32_t end_y(Ref ref) const { return is_inverse(ref) ? (*this)[ref].y : (*this)[ref].y + (*this)[ref].dy; }

    struct Spot { int64_t x, y; };
    Spot low(Ref ref) const { return { (*this)[ref].x, (*this)[ref].y }; }
    Spot start(Ref ref) const { return is_inverse(ref) ? high(ref) : low(ref); }
    Spot end(Ref ref) const { return is_inverse(ref) ? low(ref) : high(ref); }

    static int64_t turn(const Spot &a, const Spot &b, const Spot &c) { return (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x); }
    int64_t        across(Ref line, const Spot &spot) const
    {
        const SweepSite &site = (*this)[line];
        const int64_t    out  = site.dx * (spot.y - site.y) - site.dy * (spot.x - site.x);
        return is_inverse(line) ? -out : out;
    }

private:
    Spot high(Ref ref) const { return { int64_t((*this)[ref].x) + (*this)[ref].dx, int64_t((*this)[ref].y) + (*this)[ref].dy }; }

    std::vector<SweepSite> m_table;
};

struct BeachKey { SweepSites::Ref left, right; };

class BeachOrder
{
public:
    using is_transparent = void;

    struct Arrival { SweepSites::Ref ref; };

    explicit BeachOrder(const SweepSites &sites) : m_sites(&sites) {}

    bool operator()(const BeachKey &key, const Arrival &arrival) const
    {
        const SweepSites &sites = *m_sites;
        const SweepSite  &added = sites[arrival.ref];
        if (sites[newest(key)].x < added.x)
            return this->reaches(key, sites.low(arrival.ref));
        return (*this)(key, BeachKey{ arrival.ref, arrival.ref });
    }

    bool operator()(const BeachKey &l, const BeachKey &r) const
    {
        const SweepSites &sites = *m_sites;
        const Ref         site1 = newest(l), site2 = newest(r);
        const int32_t     x1 = sites[site1].x, x2 = sites[site2].x;
        if (x1 < x2)
            return this->reaches(l, sites.low(site2));
        if (x1 > x2)
            return !this->reaches(r, sites.low(site1));
        const size_t index1 = SweepSites::index(site1), index2 = SweepSites::index(site2);
        if (index1 == index2)
            return this->height(l, true) < this->height(r, true);
        if (index1 < index2) {
            const std::pair<int32_t, int> y1 = this->height(l, false), y2 = this->height(r, true);
            return y1.first != y2.first ? y1.first < y2.first : !SweepSites::is_segment(site1) && y1.second < 0;
        }
        const std::pair<int32_t, int> y1 = this->height(l, true), y2 = this->height(r, false);
        return y1.first != y2.first ? y1.first < y2.first : SweepSites::is_segment(site2) || y2.second > 0;
    }

private:
    using Ref  = SweepSites::Ref;
    using Spot = SweepSites::Spot;

    static Ref newest(const BeachKey &key) { return SweepSites::index(key.left) > SweepSites::index(key.right) ? key.left : key.right; }

    std::pair<int32_t, int> height(const BeachKey &key, bool added) const
    {
        const size_t left = SweepSites::index(key.left), right = SweepSites::index(key.right);
        if (left == right)
            return { m_sites->start_y(key.left), 0 };
        if (left > right)
            return { !added && SweepSites::is_segment(key.left) && m_sites->is_vertical(key.left) ? m_sites->start_y(key.left) : m_sites->end_y(key.left), 1 };
        return { m_sites->start_y(key.right), -1 };
    }

    double point_arc(Ref ref, const Spot &spot) const
    {
        const SweepSite &site = (*m_sites)[ref];
        const double     dx = double(site.x - spot.x), dy = double(site.y - spot.y);
        return (dx * dx + dy * dy) / (2. * dx);
    }

    double segment_arc(Ref ref, const Spot &spot) const
    {
        const SweepSite &site = (*m_sites)[ref];
        return site.slope[ref & 1] * double(site.arc_x * (spot.y - site.y) - site.arc_y * (spot.x - site.x));
    }

    bool reaches(const BeachKey &key, const Spot &spot) const
    {
        const Ref left = key.left, right = key.right;
        if (SweepSites::is_segment(left)) {
            if (!SweepSites::is_segment(right))
                return this->reaches_past_segment(right, left, spot, true);
            if (SweepSites::index(left) == SweepSites::index(right))
                return m_sites->across(left, spot) > 0;
            return this->segment_arc(left, spot) < this->segment_arc(right, spot);
        }
        if (SweepSites::is_segment(right))
            return this->reaches_past_segment(left, right, spot, false);
        const SweepSite &l = (*m_sites)[left], &r = (*m_sites)[right];
        if (l.x > r.x) {
            if (spot.y <= l.y)
                return false;
        } else if (l.x < r.x) {
            if (spot.y >= r.y)
                return true;
        } else
            return int64_t(l.y) + r.y < spot.y * 2;
        return this->point_arc(left, spot) < this->point_arc(right, spot);
    }

    bool reaches_past_segment(Ref point, Ref segment, const Spot &spot, bool reversed) const
    {
        const SweepSite &focus = (*m_sites)[point], &line = (*m_sites)[segment];
        const bool       inverse = SweepSites::is_inverse(segment);
        if (m_sites->across(segment, spot) >= 0)
            return !inverse;
        const int64_t x = spot.x - focus.x, y = spot.y - focus.y;
        if (line.dx == 0) {
            if (y < 0 && !reversed)
                return false;
            if (y > 0 && reversed)
                return true;
        } else {
            const int64_t a = inverse ? -int64_t(line.dx) : line.dx, b = inverse ? -int64_t(line.dy) : line.dy;
            if (a * y - b * x > 0) {
                if (!inverse && reversed)
                    return true;
                if (inverse && !reversed)
                    return false;
            } else {
                const double dx = double(x), dy = double(y), l = double(a) * (dy + dx) * (dy - dx), r = (2. * double(b)) * dx * dy;
                using Ulps = boost::polygon::detail::ulp_comparison<double>;
                const typename Ulps::Result order = Ulps()(l, r, 4);
                if (order != Ulps::EQUAL && (order == Ulps::MORE) != reversed)
                    return reversed;
            }
        }
        return reversed != (this->point_arc(point, spot) < this->segment_arc(segment, spot));
    }

    const SweepSites *m_sites;
};

template<typename Event> class BeachLine
{
public:
    using Index = uint32_t;
    using Ref   = SweepSites::Ref;

    struct Node
    {
        Index    parent = 0, child[2] = { 0, 0 }, previous = 0, next = 0;
        uint32_t red = 0;
        BeachKey key{ 0, 0 };
        Event   *event = nullptr;
        void    *edge  = nullptr;
    };

    explicit BeachLine(const SweepSites &sites) : m_order(sites), m_nodes(1) {}

    void reserve(size_t count) { m_nodes.reserve(count + 1); }

    Node&       operator[](Index i) { return m_nodes[i]; }
    const Node& operator[](Index i) const { return m_nodes[i]; }
    Index       first() const { return m_nodes[end].next; }
    Index       last() const { return m_nodes[end].previous; }

    Index lower_bound(Ref arrival) const
    {
        Index found = end;
        for (Index at = m_nodes[end].parent; at != 0;) {
            const Node &node   = m_nodes[at];
            const bool  before = m_order(node.key, BeachOrder::Arrival{ arrival });
            found              = before ? found : at;
            at                 = node.child[before];
        }
        return found;
    }

    Index insert_before(Index next, const BeachKey &key, void *edge)
    {
        const Index previous = m_nodes[next].previous;
        if (m_nodes[end].parent == 0)
            return this->attach(end, 0, end, end, key, edge);
        if (previous != end && m_nodes[previous].child[1] == 0)
            return this->attach(previous, 1, previous, next, key, edge);
        return this->attach(next, 0, previous, next, key, edge);
    }

    void append(const BeachKey &key, void *edge)
    {
        if (m_nodes[end].parent == 0 || m_order(m_nodes[this->last()].key, key)) {
            this->insert_before(end, key, edge);
            return;
        }
        Index parent = end;
        bool  before = true;
        for (Index at = m_nodes[end].parent; at != 0; at = m_nodes[at].child[!before]) {
            parent = at;
            before = m_order(key, m_nodes[at].key);
        }
        const Index previous = before ? m_nodes[parent].previous : parent;
        if (previous == end || m_order(m_nodes[previous].key, key))
            this->attach(parent, before ? 0 : 1, previous, m_nodes[previous].next, key, edge);
    }

    void erase(Index gone)
    {
        Node &node = m_nodes[gone];
        m_nodes[node.previous].next = node.next;
        m_nodes[node.next].previous = node.previous;

        Index spliced = gone, child, above;
        if (node.child[0] == 0)
            child = node.child[1];
        else if (node.child[1] == 0)
            child = node.child[0];
        else {
            spliced = node.next;
            child   = m_nodes[spliced].child[1];
        }
        bool was_red = m_nodes[spliced].red != 0;
        if (spliced == gone) {
            above = node.parent;
            if (child != 0)
                m_nodes[child].parent = above;
            this->replace_child(above, gone, child);
        } else {
            Node &heir                    = m_nodes[spliced];
            m_nodes[node.child[0]].parent = spliced;
            heir.child[0]                 = node.child[0];
            if (spliced == node.child[1])
                above = spliced;
            else {
                above = heir.parent;
                if (child != 0)
                    m_nodes[child].parent = above;
                m_nodes[above].child[0]       = child;
                heir.child[1]                 = node.child[1];
                m_nodes[node.child[1]].parent = spliced;
            }
            this->replace_child(node.parent, gone, spliced);
            heir.parent = node.parent;
            heir.red    = node.red;
        }
        if (!was_red)
            this->restore_black(child, above);
        node.next = m_free;
        m_free    = gone;
    }

    static constexpr Index end = 0;

private:
    bool red(Index i) const { return m_nodes[i].red != 0; }

    void replace_child(Index parent, Index from, Index to)
    {
        if (parent == end)
            m_nodes[end].parent = to;
        else
            m_nodes[parent].child[m_nodes[parent].child[1] == from] = to;
    }

    void rotate(Index top, int side)
    {
        const Index up    = m_nodes[top].child[!side];
        const Index inner = m_nodes[up].child[side];
        m_nodes[top].child[!side] = inner;
        if (inner != 0)
            m_nodes[inner].parent = top;
        m_nodes[up].parent = m_nodes[top].parent;
        this->replace_child(m_nodes[top].parent, top, up);
        m_nodes[up].child[side] = top;
        m_nodes[top].parent     = up;
    }

    Index attach(Index parent, int side, Index previous, Index next, const BeachKey &key, void *edge)
    {
        Index added = m_free;
        if (added != 0)
            m_free = m_nodes[added].next;
        else {
            added = Index(m_nodes.size());
            m_nodes.emplace_back();
        }
        Node &node    = m_nodes[added];
        node.parent   = parent;
        node.child[0] = node.child[1] = 0;
        node.previous = previous;
        node.next     = next;
        node.red      = 1;
        node.key      = key;
        node.event    = nullptr;
        node.edge     = edge;
        m_nodes[previous].next = added;
        m_nodes[next].previous = added;
        if (parent == end)
            m_nodes[end].parent = added;
        else
            m_nodes[parent].child[side] = added;

        Index at = added;
        while (at != m_nodes[end].parent && this->red(m_nodes[at].parent)) {
            Index       above = m_nodes[at].parent;
            const Index top   = m_nodes[above].parent;
            const int   of    = m_nodes[top].child[1] == above;
            const Index uncle = m_nodes[top].child[!of];
            if (uncle != 0 && this->red(uncle)) {
                m_nodes[above].red = m_nodes[uncle].red = 0;
                m_nodes[top].red   = 1;
                at                 = top;
                continue;
            }
            if (at == m_nodes[above].child[!of]) {
                at = above;
                this->rotate(at, of);
                above = m_nodes[at].parent;
            }
            m_nodes[above].red = 0;
            m_nodes[top].red   = 1;
            this->rotate(top, !of);
        }
        m_nodes[m_nodes[end].parent].red = 0;
        return added;
    }

    void restore_black(Index at, Index above)
    {
        while (at != m_nodes[end].parent && !this->red(at)) {
            const int side    = m_nodes[above].child[0] != at;
            Index     sibling = m_nodes[above].child[!side];
            if (this->red(sibling)) {
                m_nodes[sibling].red = 0;
                m_nodes[above].red   = 1;
                this->rotate(above, side);
                sibling = m_nodes[above].child[!side];
            }
            if (!this->red(m_nodes[sibling].child[0]) && !this->red(m_nodes[sibling].child[1])) {
                m_nodes[sibling].red = 1;
                at                   = above;
                above                = m_nodes[above].parent;
                continue;
            }
            if (!this->red(m_nodes[sibling].child[!side])) {
                m_nodes[m_nodes[sibling].child[side]].red = 0;
                m_nodes[sibling].red                      = 1;
                this->rotate(sibling, !side);
                sibling = m_nodes[above].child[!side];
            }
            m_nodes[sibling].red = m_nodes[above].red;
            m_nodes[above].red   = 0;
            if (m_nodes[sibling].child[!side] != 0)
                m_nodes[m_nodes[sibling].child[!side]].red = 0;
            this->rotate(above, side);
            break;
        }
        if (at != 0)
            m_nodes[at].red = 0;
    }

    BeachOrder        m_order;
    std::vector<Node> m_nodes;
    Index             m_free = 0;
};

#ifdef PANCAKE_X86_ASM
extern "C" size_t pancake_queue_descend(void *entries, size_t count, size_t hole);
extern "C" int    pancake_centres_point_and_segments(void *batch);
extern "C" int    pancake_centres_segments(void *batch);

inline bool use_queue_descend()
{
    static const bool enabled = !std::getenv("PANCAKE_DISABLE_QUEUE_ASM");
    return enabled;
}

inline bool use_centre_batches()
{
    static const bool enabled = avx512_enabled("PANCAKE_DISABLE_CENTRES_ASM") && __builtin_cpu_supports("avx512cd") && __builtin_cpu_supports("avx512ifma");
    return enabled;
}
#endif

template<typename Diagram> class VoronoiSweep
{
    using Predicates = boost::polygon::detail::voronoi_predicates<VoronoiTraits>;
    using Point      = boost::polygon::detail::point_2d<boost::int32_t>;
    using Site       = VoronoiSite;
    using Ref        = SweepSites::Ref;
    using Circle     = VoronoiCircle;
    using Shape      = VoronoiCircle::Shape;
    using Maker      = VoronoiCircleMaker<Site, Circle>;
    using Formation  = typename Predicates::template lazy_circle_formation_functor<Site, Circle>;
    using Ulps       = boost::polygon::detail::ulp_comparison<double>;

    struct Event
    {
        double   x, y, lower_x;
        Ref      sites[3];
        uint32_t node;
        Shape    shape;
        uint8_t  index, pending;
        bool     sketched, estimated, active;
    };

    using Beach    = BeachLine<Event>;
    using Iterator = typename Beach::Index;
    using EndPoint = std::pair<Point, Iterator>;

    struct Entry
    {
        int64_t key;
        Event  *event;
    };
    static_assert(sizeof(Entry) == 16 && offsetof(Entry, key) == 0);

    struct LaterEndPoint
    {
        bool operator()(const EndPoint &l, const EndPoint &r) const { return typename Predicates::template point_comparison_predicate<Point>()(r.first, l.first); }
    };

    static constexpr double  key_scale = 128.;
    static constexpr int64_t key_limit = int64_t(1) << 60, key_margin = 4;
    static constexpr double  sketch_limit = 0.5 / key_scale;
    static constexpr int     ulps = 64;

public:
    explicit VoronoiSweep(Diagram &diagram) : m_diagram(diagram) {}

    void reserve(size_t segments) { m_inserted.reserve(3 * segments); }

    static bool fits(const Point &point) { return Circles::fits(point); }

    void insert_segment(const Point &from, const Point &to)
    {
        using namespace boost::polygon;
        const auto add = [this](Site site, SourceCategory category) { m_inserted.push_back(site.initial_index(m_segments).source_category(category)); };
        add(Site(from), SOURCE_CATEGORY_SEGMENT_START_POINT);
        add(Site(to), SOURCE_CATEGORY_SEGMENT_END_POINT);
        if (typename Predicates::template point_comparison_predicate<Point>()(from, to))
            add(Site(from, to), SOURCE_CATEGORY_INITIAL_SEGMENT);
        else
            add(Site(to, from), SOURCE_CATEGORY_REVERSE_SEGMENT);
        ++m_segments;
    }

    void construct()
    {
        m_diagram._reserve(m_inserted.size());
        this->sort_sites();
        m_table.assign(m_sites);
        this->start_beach_line();
        while (!m_queue.empty() || m_next_site < m_sites.size()) {
            if (m_queue.empty() || (m_next_site < m_sites.size() && this->site_comes_first()))
                this->process_sites();
            else
                this->process_circle();
            while (!m_queue.empty() && !m_queue.front().event->active)
                this->drop_first_circle();
        }
#ifdef PANCAKE_X86_ASM
        this->fill_centres();
#endif
        m_diagram._build();
    }

private:
    const Site& site(Ref ref) const { return m_sites[SweepSites::index(ref)]; }

    Site directed(Ref ref) const
    {
        Site out = this->site(ref);
        if (SweepSites::is_inverse(ref))
            out.inverse();
        return out;
    }

    void sort_sites()
    {
        struct Place
        {
            int32_t  x;
            uint32_t index;
        };
        std::vector<Place> places;
        places.reserve(m_inserted.size());
        for (size_t i = 0; i < m_inserted.size(); ++i)
            places.push_back({ m_inserted[i].x0(), uint32_t(i) });
        std::sort(places.begin(), places.end(), [this](const Place &l, const Place &r) { return l.x != r.x ? l.x < r.x : m_event_order(m_inserted[l.index], m_inserted[r.index]); });
        m_sites.reserve(m_inserted.size());
        for (const Place &place : places)
            if (const Site &site = m_inserted[place.index]; m_sites.empty() || m_sites.back() != site)
                m_sites.push_back(Site(site).sorted_index(m_sites.size()));
    }

    void start_beach_line()
    {
        if (m_sites.empty())
            return;
        if (m_sites.size() == 1) {
            m_diagram._process_single_site(m_sites.front());
            ++m_next_site;
            return;
        }
        while (m_next_site < m_sites.size() && Predicates::is_vertical(m_sites[m_next_site].point0(), m_sites.front().point0()) &&
               Predicates::is_vertical(m_sites[m_next_site]))
            ++m_next_site;
        if (m_next_site == 1) {
            this->insert_arc(m_table.ref(0), m_table.ref(0), m_table.ref(1), Beach::end);
            ++m_next_site;
        } else
            for (size_t i = 1; i < m_next_site; ++i)
                m_beach_line.append({ m_table.ref(i - 1), m_table.ref(i) }, m_diagram._insert_new_edge(m_sites[i - 1], m_sites[i]).first);
    }

    bool site_comes_first()
    {
        const int32_t x     = m_sites[m_next_site].x0();
        const Entry  &first = m_queue.front();
        const int64_t gap   = first.key - int64_t(x) * int64_t(key_scale);
        if (!m_keys_unordered && (gap > key_margin || gap < -key_margin))
            return gap > 0;
        this->settle(*first.event, Circle::LowerX);
        return Ulps()(double(x), first.event->lower_x, ulps) == Ulps::LESS;
    }

    void process_sites()
    {
        Ref    site = m_table.ref(m_next_site);
        size_t last = m_next_site + 1;
        if (!SweepSites::is_segment(site)) {
            while (!m_end_points.empty() && m_end_points.top().first == m_sites[m_next_site].point0()) {
                const Iterator ended = m_end_points.top().second;
                m_end_points.pop();
                m_beach_line.erase(ended);
            }
        } else
            while (last < m_sites.size() && m_sites[last].is_segment() && m_sites[last].point0() == m_sites[m_next_site].point0())
                ++last;

        Iterator right = m_beach_line.lower_bound(site);
        for (; m_next_site != last; ++m_next_site) {
            site                = m_table.ref(m_next_site);
            const Iterator left = m_beach_line[right].previous;
            const Ref      back = SweepSites::is_segment(site) ? SweepSites::inverse(site) : site;
            if (right == Beach::end) {
                const BeachKey key = m_beach_line[left].key;
                right              = this->insert_arc(key.right, key.right, site, right);
                this->activate(key.left, key.right, site, right);
            } else if (left == Beach::end) {
                const BeachKey key   = m_beach_line[right].key;
                const Iterator added = this->insert_arc(key.left, key.left, site, right);
                this->activate(back, key.left, key.right, right);
                right = added;
            } else {
                const BeachKey above = m_beach_line[right].key, below = m_beach_line[left].key;
                this->deactivate(right);
                const Iterator added = this->insert_arc(below.right, above.left, site, right);
                this->activate(below.left, below.right, site, added);
                this->activate(back, above.left, above.right, right);
                right = added;
            }
        }
    }

    void process_circle()
    {
        Event         *event = m_queue.front().event;
        const Iterator last  = event->node;
        if (!this->defer_centre(*event))
            this->settle(*event, Circle::CentreX | Circle::CentreY);
        const Iterator first     = m_beach_line[last].previous;
        const Ref      site1     = m_beach_line[first].key.left;
        Ref            site3     = m_beach_line[last].key.right;
        void *const    bisector1 = m_beach_line[first].edge, *const bisector2 = m_beach_line[last].edge;
        if (!SweepSites::is_segment(site1) && SweepSites::is_segment(site3)) {
            const SweepSites::Spot end = m_table.end(site3), corner = m_table.low(site1);
            if (end.x == corner.x && end.y == corner.y)
                site3 = SweepSites::inverse(site3);
        }
        m_beach_line[first].key.right = site3;
        m_beach_line[first].edge      = m_diagram._insert_new_edge(this->site(site1), this->site(site3), Circle(event->x, event->y, event->lower_x), bisector1, bisector2).first;
        m_beach_line.erase(last);
        this->drop_first_circle();
        if (const Iterator below = m_beach_line[first].previous; below != Beach::end) {
            this->deactivate(first);
            this->activate(m_beach_line[below].key.left, site1, site3, first);
        }
        if (const Iterator above = m_beach_line[first].next; above != Beach::end) {
            this->deactivate(above);
            this->activate(site1, site3, m_beach_line[above].key.right, above);
        }
    }

    Iterator insert_arc(Ref arc1, Ref arc2, Ref site, Iterator position)
    {
        const bool                    segment = SweepSites::is_segment(site);
        const Ref                     back    = segment ? SweepSites::inverse(site) : site;
        const std::pair<void*, void*> edges   = m_diagram._insert_new_edge(this->site(arc2), this->site(site));
        position = m_beach_line.insert_before(position, { back, arc2 }, edges.second);
        if (segment) {
            position = m_beach_line.insert_before(position, { site, back }, nullptr);
            m_end_points.push({ this->site(site).point1(), position });
        }
        return m_beach_line.insert_before(position, { arc1, site }, edges.first);
    }

    bool circle_exists(Shape shape, Ref a, Ref b, Ref c, int index) const
    {
        const SweepSites &t = m_table;
        switch (shape) {
        case Shape::ThreePoints: return SweepSites::turn(t.low(a), t.low(b), t.low(c)) < 0;
        case Shape::TwoPointsAndSegment: {
            const SweepSites::Spot p = t.low(a), q = t.low(b), start = t.start(c), end = t.end(c);
            if (index == 2)
                return start.x != p.x || start.y != p.y || end.x != q.x || end.y != q.y;
            const bool right1 = SweepSites::turn(p, q, start) < 0, right2 = SweepSites::turn(p, q, end) < 0;
            if (index == 1 && p.x >= q.x)
                return right1;
            if (index == 3 && q.x >= p.x)
                return right2;
            return right1 || right2;
        }
        case Shape::PointAndTwoSegments:
            if (SweepSites::index(b) == SweepSites::index(c))
                return false;
            if (index == 2) {
                if (!SweepSites::is_inverse(b) && SweepSites::is_inverse(c))
                    return false;
                if (SweepSites::is_inverse(b) == SweepSites::is_inverse(c) && SweepSites::turn(t.start(b), t.low(a), t.end(c)) >= 0)
                    return false;
            }
            return true;
        case Shape::ThreeSegments: return SweepSites::index(a) != SweepSites::index(b) && SweepSites::index(b) != SweepSites::index(c);
        }
        return false;
    }

    bool sketch(const Event &event, Sketch &out) const
    {
        const SweepSite &a = m_table[event.sites[0]], &b = m_table[event.sites[1]], &c = m_table[event.sites[2]];
        const double     side_a = SweepSites::side(event.sites[0]), side_b = SweepSites::side(event.sites[1]), side_c = SweepSites::side(event.sites[2]);
        switch (event.shape) {
        case Shape::ThreePoints: return false;
        case Shape::TwoPointsAndSegment:
            if (!sketch_two_points_and_segment(a, b, c, side_c, event.index == 2, out))
                return false;
            break;
        case Shape::PointAndTwoSegments:
            if (!sketch_point_and_two_segments(a, b, side_b, c, side_c, event.index == 2, out))
                return false;
            break;
        case Shape::ThreeSegments:
            if (!sketch_three_segments(a, side_a, b, side_b, c, side_c, out))
                return false;
            break;
        }
        out.error += (std::abs(out.lower_x) + std::abs(out.y)) * (1. / double(uint64_t(1) << 45));
        return out.error <= sketch_limit;
    }

    void resolve(Event &event)
    {
        const Ref       *sites = event.sites;
        const SweepSite &a = m_table[sites[0]], &b = m_table[sites[1]], &c = m_table[sites[2]];
        constexpr int    everything = Circle::CentreX | Circle::CentreY | Circle::LowerX;
        if (event.shape == Shape::PointAndTwoSegments) {
            const int64_t turn      = (int64_t(b.dx) * c.dy - int64_t(b.dy) * c.dx) * (SweepSites::is_inverse(sites[1]) != SweepSites::is_inverse(sites[2]) ? -1 : 1);
            const bool    at_corner = turn != 0 && m_table.across(sites[1], m_table.low(sites[0])) == 0 && m_table.across(sites[2], m_table.low(sites[0])) == 0;
            if ((event.estimated || at_corner) &&
                vague_point_and_two_segments(a, b, SweepSites::side(sites[1]), c, SweepSites::side(sites[2]), at_corner, at_corner ? double(a.x) : event.x,
                                             at_corner ? double(a.y) : event.y, at_corner ? double(a.x) : event.lower_x)) {
                if (at_corner) {
                    const Circles::One factor(turn);
                    event.x       = Circles::multiply(factor, Circles::One(a.x)).value() / double(turn);
                    event.y       = Circles::multiply(factor, Circles::One(a.y)).value() / double(turn);
                    event.lower_x = event.x;
                } else
                    event.pending = everything;
                return;
            }
        } else if (event.shape == Shape::ThreeSegments && event.estimated &&
                   vague_three_segments(a, SweepSites::side(sites[0]), b, SweepSites::side(sites[1]), c, SweepSites::side(sites[2]), event.x, event.y, event.lower_x)) {
            event.pending = everything;
            return;
        }
        Circle     circle;
        const Site site1 = this->directed(sites[0]), site2 = this->directed(sites[1]), site3 = this->directed(sites[2]);
        switch (event.shape) {
        case Shape::ThreePoints: m_formation.ppp(site1, site2, site3, circle); break;
        case Shape::TwoPointsAndSegment: m_formation.pps(site1, site2, site3, event.index, circle); break;
        case Shape::PointAndTwoSegments: m_formation.pss(site1, site2, site3, event.index, circle); break;
        case Shape::ThreeSegments: m_formation.sss(site1, site2, site3, circle); break;
        }
        event.x         = circle.x();
        event.y         = circle.y();
        event.lower_x   = circle.lower_x();
        event.pending   = circle.pending;
        event.estimated = false;
    }

    void settle(Event &event, int parts)
    {
        if (event.sketched) {
            event.sketched = false;
            this->resolve(event);
        }
        const int wanted = event.pending & parts;
        if (wanted == 0)
            return;
        event.pending &= ~wanted;
        Circle circle(event.x, event.y, event.lower_x);
        Maker::compute(event.shape, this->directed(event.sites[0]), this->directed(event.sites[1]), this->directed(event.sites[2]), event.index, circle,
                       (wanted & Circle::CentreX) != 0, (wanted & Circle::CentreY) != 0, (wanted & Circle::LowerX) != 0);
        event.x       = circle.x();
        event.y       = circle.y();
        event.lower_x = circle.lower_x();
    }

#ifdef PANCAKE_X86_ASM
    struct DeferredCentre
    {
        Ref      sites[3];
        uint32_t vertex;
        uint8_t  index;
    };

    struct alignas(64) CentreBatch
    {
        static constexpr size_t lanes = 8;

        int64_t sites[12][lanes];
        double  spare[2][lanes];
    };

    bool defer_centre(Event &event)
    {
        if (!m_batches || (event.shape != Shape::PointAndTwoSegments && event.shape != Shape::ThreeSegments))
            return false;
        if (event.sketched) {
            event.sketched = false;
            this->resolve(event);
        }
        constexpr int centre = Circle::CentreX | Circle::CentreY;
        if ((event.pending & centre) != centre)
            return false;
        m_deferred[event.shape == Shape::ThreeSegments].push_back({ { event.sites[0], event.sites[1], event.sites[2] }, uint32_t(m_diagram.num_vertices()), event.index });
        return true;
    }

    void fill_centres()
    {
        constexpr size_t lanes = CentreBatch::lanes;
        for (int segments = 0; segments < 2; ++segments) {
            const std::vector<DeferredCentre> &deferred = m_deferred[segments];
            for (size_t first = 0; first < deferred.size(); first += lanes) {
                CentreBatch  batch;
                const size_t count = std::min(lanes, deferred.size() - first);
                for (size_t lane = 0; lane < lanes; ++lane) {
                    const DeferredCentre &centre = deferred[first + std::min(lane, count - 1)];
                    size_t                row    = 0;
                    const auto            put    = [&batch, &row, lane](const SweepSites::Spot &spot) {
                        batch.sites[row++][lane] = spot.x;
                        batch.sites[row++][lane] = spot.y;
                    };
                    if (segments) {
                        for (const Ref site : centre.sites) {
                            put(m_table.start(site));
                            put(m_table.end(site));
                        }
                    } else {
                        put(m_table.low(centre.sites[0]));
                        put(m_table.end(centre.sites[1]));
                        put(m_table.start(centre.sites[1]));
                        put(m_table.start(centre.sites[2]));
                        put(m_table.end(centre.sites[2]));
                        batch.sites[row][lane] = centre.index == 2 ? -1 : 0;
                    }
                }
                const int     valid = segments ? pancake_centres_segments(&batch) : pancake_centres_point_and_segments(&batch);
                const int     row   = segments ? 12 : 11;
                double        xs[lanes], ys[lanes];
                std::memcpy(xs, reinterpret_cast<const char*>(&batch) + row * sizeof(xs), sizeof(xs));
                std::memcpy(ys, reinterpret_cast<const char*>(&batch) + (row + 1) * sizeof(ys), sizeof(ys));
                for (size_t lane = 0; lane < count; ++lane) {
                    const DeferredCentre &centre = deferred[first + lane];
                    if ((valid >> lane & 1) == 0) {
                        Circle circle(0., 0., 0.);
                        Maker::compute(segments ? Shape::ThreeSegments : Shape::PointAndTwoSegments, this->directed(centre.sites[0]), this->directed(centre.sites[1]),
                                       this->directed(centre.sites[2]), centre.index, circle, true, true, false);
                        xs[lane] = circle.x();
                        ys[lane] = circle.y();
                    }
                    using Vertex = typename Diagram::vertex_type;
                    const_cast<Vertex&>(m_diagram.vertices()[centre.vertex]) = Vertex(xs[lane], ys[lane]);
                }
            }
        }
    }

    const bool                  m_descends = use_queue_descend(), m_batches = use_centre_batches();
    std::vector<DeferredCentre> m_deferred[2];
#else
    bool defer_centre(Event &) { return false; }
#endif

    bool leaves_vertical_segment(Event &event)
    {
        for (const Ref ref : event.sites) {
            if (!SweepSites::is_segment(ref) || !m_table.is_vertical(ref))
                continue;
            const double low = double(m_table[ref].y), high = low + double(m_table[ref].dy);
            if (event.sketched && event.estimated) {
                constexpr double margin = 2. * sketch_limit;
                if (event.y < low - margin || event.y > high + margin)
                    return true;
                if (event.y > low + margin && event.y < high - margin)
                    continue;
            }
            this->settle(event, Circle::CentreY);
            if (Ulps()(event.y, low, ulps) == Ulps::LESS || Ulps()(event.y, high, ulps) == Ulps::MORE)
                return true;
        }
        return false;
    }

    struct Arrangement
    {
        Shape   shape;
        uint8_t index, order[3];
    };

    void activate(Ref site1, Ref site2, Ref site3, Iterator node)
    {
        static constexpr Arrangement arrangements[8] = {
            { Shape::ThreePoints, 0, { 0, 1, 2 } },         { Shape::TwoPointsAndSegment, 3, { 0, 1, 2 } }, { Shape::TwoPointsAndSegment, 2, { 0, 2, 1 } },
            { Shape::PointAndTwoSegments, 1, { 0, 1, 2 } }, { Shape::TwoPointsAndSegment, 1, { 1, 2, 0 } }, { Shape::PointAndTwoSegments, 2, { 1, 0, 2 } },
            { Shape::PointAndTwoSegments, 3, { 2, 0, 1 } }, { Shape::ThreeSegments, 0, { 0, 1, 2 } }
        };
        const Arrangement &arrangement = arrangements[((site1 & 2) << 1) | (site2 & 2) | ((site3 & 2) >> 1)];
        const Ref          given[3]    = { site1, site2, site3 };
        const Ref          a = given[arrangement.order[0]], b = given[arrangement.order[1]], c = given[arrangement.order[2]];
        if (!this->circle_exists(arrangement.shape, a, b, c, arrangement.index))
            return;
        Event *const event = static_cast<Event*>(m_event_memory.take(sizeof(Event)));
        event->sites[0]    = a;
        event->sites[1]    = b;
        event->sites[2]    = c;
        event->node        = node;
        event->shape       = arrangement.shape;
        event->index       = arrangement.index;
        event->pending     = 0;
        event->sketched    = true;
        event->active      = true;
        Sketch sketch{ 0., 0., 0., 0. };
        event->estimated = this->sketch(*event, sketch);
        event->x         = sketch.x;
        event->y         = sketch.y;
        event->lower_x   = sketch.lower_x;
        if (this->leaves_vertical_segment(*event)) {
            m_event_memory.give(event, sizeof(Event));
            return;
        }
        double lower_x = sketch.lower_x;
        if (!event->estimated) {
            this->settle(*event, Circle::LowerX);
            lower_x = event->lower_x;
            if (lower_x != lower_x)
                m_keys_unordered = true;
        }
        const double  scaled = lower_x * key_scale;
        const int64_t key    = scaled < double(key_limit) ? scaled > -double(key_limit) ? int64_t(scaled) : -key_limit : key_limit;
        this->push({ key, event });
        m_beach_line[node].event = event;
    }

    void deactivate(Iterator node)
    {
        if (Event *&event = m_beach_line[node].event; event != nullptr) {
            event->active = false;
            event         = nullptr;
        }
    }

    bool settled_later(Event &l, Event &r)
    {
        this->settle(l, Circle::LowerX);
        this->settle(r, Circle::LowerX);
        if (l.lower_x != r.lower_x)
            return r.lower_x < l.lower_x;
        const auto rough = [](const Event &event) { return (event.pending & Circle::CentreY) != 0 && event.estimated; };
        if (rough(l) || rough(r)) {
            constexpr double margin = 4. * sketch_limit;
            if (const double gap = l.y - r.y; (rough(l) || (l.pending & Circle::CentreY) == 0) && (rough(r) || (r.pending & Circle::CentreY) == 0) && std::abs(gap) > margin)
                return gap > 0.;
        }
        this->settle(l, Circle::CentreY);
        this->settle(r, Circle::CentreY);
        return r.y < l.y;
    }

    bool later(const Entry &l, const Entry &r)
    {
        const int64_t gap = l.key - r.key;
        if (!m_keys_unordered && (gap > key_margin || gap < -key_margin))
            return gap > 0;
        return this->settled_later(*l.event, *r.event);
    }

    void rise(size_t hole, const Entry entry)
    {
        while (hole > 0) {
            const size_t parent = (hole - 1) / 2;
            if (!this->later(m_queue[parent], entry))
                break;
            m_queue[hole] = m_queue[parent];
            hole          = parent;
        }
        m_queue[hole] = entry;
    }

    void push(const Entry &entry)
    {
        m_queue.push_back(entry);
        this->rise(m_queue.size() - 1, entry);
    }

    void drop_first_circle()
    {
        m_event_memory.give(m_queue.front().event, sizeof(Event));
        const Entry  entry = m_queue.back();
        const size_t count = m_queue.size() - 1;
        size_t       hole  = 0;
        while (2 * hole + 2 < count) {
#ifdef PANCAKE_X86_ASM
            if (!m_keys_unordered && m_descends) {
                hole = pancake_queue_descend(m_queue.data(), count, hole);
                if (2 * hole + 2 >= count)
                    break;
            }
#endif
            size_t child = 2 * hole + 2;
            if (this->later(m_queue[child], m_queue[child - 1]))
                --child;
            m_queue[hole] = m_queue[child];
            hole          = child;
        }
        if (2 * hole + 2 == count) {
            m_queue[hole] = m_queue[count - 1];
            hole          = count - 1;
        }
        m_queue.pop_back();
        if (count > 0)
            this->rise(hole, entry);
    }

    Diagram          &m_diagram;
    std::vector<Site> m_inserted, m_sites;
    SweepSites        m_table;
    size_t            m_segments = 0, m_next_site = 0;
    NodePool          m_event_memory;
    Beach             m_beach_line{ m_table };

    std::priority_queue<EndPoint, std::vector<EndPoint>, LaterEndPoint> m_end_points;
    std::vector<Entry>                                                  m_queue;
    bool                                                                m_keys_unordered = false;

    typename Predicates::template event_comparison_predicate<Site, Circle> m_event_order;
    Formation                                                              m_formation;
};

#ifdef PANCAKE_X86_ASM
class AsmVoronoiArena
{
public:
    ~AsmVoronoiArena() { this->release(); }

    void* get(size_t bytes)
    {
        if (bytes > m_size) {
            this->release();
            m_base = ::mmap(nullptr, 2 * bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (m_base == MAP_FAILED)
                m_base = nullptr;
            else
                m_size = 2 * bytes;
        }
        return m_base;
    }

    static bool enabled()
    {
        static const bool enabled = avx512_enabled("PANCAKE_DISABLE_VORONOI_ASM") && __builtin_cpu_supports("avx512cd") &&
                                    __builtin_cpu_supports("avx512ifma") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("lzcnt");
        return enabled;
    }

private:
    void release()
    {
        if (m_base != nullptr)
            ::munmap(m_base, m_size);
        m_base = nullptr;
        m_size = 0;
    }

    void  *m_base = nullptr;
    size_t m_size = 0;
};

template<typename T> T* sized_storage(const std::vector<T> &from, size_t count)
{
    std::vector<T> &to = const_cast<std::vector<T>&>(from);
    struct Parts { T *first, *last, *end; };
    static_assert(sizeof(Parts) == sizeof(to) && std::is_trivially_copyable_v<T>);
    to.clear();
    to.reserve(count);
    reinterpret_cast<Parts&>(to).last = to.data() + count;
    return to.data();
}

inline bool build_voronoi_asm(const std::vector<av_segment> &segments, boost::polygon::voronoi_diagram<double> *diagram)
{
    static thread_local AsmVoronoiArena arena;
    void *memory = arena.get(av_arena_bytes(segments.size()));
    av_diagram built;
    if (memory == nullptr || av_build(segments.data(), uint32_t(segments.size()), memory, &built) != 0)
        return false;
    using Boost = boost::polygon::voronoi_diagram<double>;
    static_assert(sizeof(Boost::cell_type) == 24 && sizeof(Boost::vertex_type) == 32 && sizeof(Boost::edge_type) == 48);
    av_export_boost(&built, sized_storage(diagram->cells(), built.cells), sized_storage(diagram->vertices(), built.vertices), sized_storage(diagram->edges(), built.edges));
    return true;
}
#endif

template<typename SegmentIterator, typename Diagram>
void build_voronoi(SegmentIterator begin, SegmentIterator end, Diagram *diagram)
{
    using Segment = typename std::iterator_traits<SegmentIterator>::value_type;
    using Traits  = boost::polygon::segment_traits<Segment>;
    using Point   = boost::polygon::detail::point_2d<boost::int32_t>;

    const auto to_point = [](const auto &point) {
        using PointTraits = boost::polygon::point_traits<std::decay_t<decltype(point)>>;
        return Point(boost::int32_t(PointTraits::get(point, boost::polygon::HORIZONTAL)), boost::int32_t(PointTraits::get(point, boost::polygon::VERTICAL)));
    };
    if (!std::all_of(begin, end, [&to_point](const Segment &segment) {
            return VoronoiSweep<Diagram>::fits(to_point(Traits::get(segment, boost::polygon::LOW))) && VoronoiSweep<Diagram>::fits(to_point(Traits::get(segment, boost::polygon::HIGH)));
        })) {
        boost::polygon::voronoi_builder<boost::int32_t, VoronoiTraits> builder;
        for (; begin != end; ++begin) {
            const Point from = to_point(Traits::get(*begin, boost::polygon::LOW)), to = to_point(Traits::get(*begin, boost::polygon::HIGH));
            builder.insert_segment(from.x(), from.y(), to.x(), to.y());
        }
        builder.construct(diagram);
        return;
    }
#ifdef PANCAKE_X86_ASM
    if constexpr (std::is_same_v<Diagram, boost::polygon::voronoi_diagram<double>>)
        if (AsmVoronoiArena::enabled()) {
            static thread_local std::vector<av_segment> segments;
            segments.clear();
            segments.reserve(size_t(std::distance(begin, end)));
            for (SegmentIterator it = begin; it != end; ++it) {
                const Point from = to_point(Traits::get(*it, boost::polygon::LOW)), to = to_point(Traits::get(*it, boost::polygon::HIGH));
                segments.push_back({ from.x(), from.y(), to.x(), to.y() });
            }
            if (build_voronoi_asm(segments, diagram))
                return;
        }
#endif
    VoronoiSweep<Diagram> sweep(*diagram);
    sweep.reserve(size_t(std::distance(begin, end)));
    for (; begin != end; ++begin)
        sweep.insert_segment(to_point(Traits::get(*begin, boost::polygon::LOW)), to_point(Traits::get(*begin, boost::polygon::HIGH)));
    sweep.construct();
}

}

#endif
