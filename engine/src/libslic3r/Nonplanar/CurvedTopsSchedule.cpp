// Curved tops port of fich-l / OrcaSlicer-Nonplanar v0.1 (AGPL-3.0).
#include "CurvedTopsSchedule.hpp"
#include "libslic3r/Nonplanar/Research.hpp"
#include "CurvedTopsAccess.hpp"

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/Exception.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/GCode/ConformalTravel.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/libslic3r.h"
#include "CurvedTopsSurface.hpp"
#include "HeadEnvelope.hpp"
#include <nlohmann/json.hpp>
#include "StageCache.hpp"
#include <map>
#include <memory>
#include "libslic3r/Print.hpp"

#include <boost/container/small_vector.hpp>
#include <boost/functional/hash.hpp>
#include <boost/log/trivial.hpp>
#include <tbb/enumerable_thread_specific.h>
#include <tbb/parallel_for.h>
#include <tbb/parallel_sort.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Slic3r {

static Nonplanar::HeadEnvelope planning_head(const PrintConfig &config)
{
    Nonplanar::HeadEnvelope head = Nonplanar::resolve_full_head_envelope(config);
    head.boxes.erase(std::remove_if(head.boxes.begin(), head.boxes.end(), [](const Nonplanar::HeadBox &box) { return box.duct; }), head.boxes.end());
    return head;
}

NonplanarClearanceModel NonplanarClearanceModel::from_print(const PrintConfig &config, double height)
{
    NonplanarClearanceModel out;
    const auto head = planning_head(config);
    if (head.empty()) throw Slic3r::SlicingError("Curved tops requires a printer head envelope.");
    out.tip_radius_mm = head.tip_flat_radius;
    out.contact_tolerance = head.contact_tolerance;
    out.contact_allowance_mm = std::min(0.1, 0.5 * height);
    std::map<double, double> radius;
    for (const auto &box : head.boxes) {
        if (box.nozzle) {
            const double floor = box.min.z() <= 0.001 ? out.contact_allowance_mm : box.min.z() + 0.05;
            const double r = std::max({std::abs(box.min.x()), std::abs(box.max.x()), std::abs(box.min.y()), std::abs(box.max.y())});
            radius[floor] = std::max(radius[floor], r);
        } else {
            constexpr double extent = 1000.;
            out.boxes.push_back({box.min.z() - head.margin,
                box.infinite_x ? -extent : box.min.x() - head.lateral_margin,
                box.infinite_x ? extent : box.max.x() + head.lateral_margin,
                box.infinite_y ? -extent : box.min.y() - head.lateral_margin,
                box.infinite_y ? extent : box.max.y() + head.lateral_margin});
        }
    }
    for (const auto &[bottom, r] : radius) out.nozzle.push_back({bottom, r});
    if (out.nozzle.empty())
        out.nozzle.push_back({out.contact_allowance_mm, Nonplanar::nozzle_land(head).boxes.front().max.x()});
    return out;
}

NonplanarClearanceModel NonplanarClearanceModel::for_object(const PrintObject &object, double height)
{
    std::string warning;
    Nonplanar::resolve_head_envelope(object.print()->config(), &warning);
    if (!warning.empty() && !object.nonplanar_surfaces().empty())
        throw Slic3r::SlicingError(object.model_object()->name + ": Curved tops needs this printer's print head model to plan head access. " + warning);
    return from_print(object.print()->config(), height);
}

const NonplanarDeferral::PathPlan* NonplanarDeferral::find(size_t layer_id, size_t source_path_id,
                                                           const Polyline3 &polyline3, bool &reversed) const
{
    if (layer_id >= layers.size() || polyline3.points.size() < 2)
        return nullptr;
    const Polyline polyline = polyline3.to_polyline();
    const auto it = layers[layer_id].find(source_path_id);
    if (it == layers[layer_id].end())
        return nullptr;
    auto close_to = [](const Point &a, const Point &b) { return (a - b).cast<double>().norm() <= 2.; };
    const Points &pts = polyline.points;
    for (const PathPlan &plan : it->second) {
        if (close_to(plan.first, pts.front()) && close_to(plan.second, pts[1]) &&
            close_to(plan.last, pts.back()) && close_to(plan.before_last, pts[pts.size() - 2])) {
            reversed = false;
            return &plan;
        }
        if (close_to(plan.first, pts.back()) && close_to(plan.second, pts[pts.size() - 2]) &&
            close_to(plan.last, pts.front()) && close_to(plan.before_last, pts[1])) {
            reversed = true;
            return &plan;
        }
    }
    return nullptr;
}

namespace {

struct Sample {
    double x, y, z;
    double half_width;
    int    layer;
    int    slot;
    size_t path_id;
    int    path;
    double s;
    int    group { -1 };
};

void collect_paths(const ExtrusionEntity *entity, std::vector<std::pair<const ExtrusionPath*, const ExtrusionEntity*>> &out)
{
    if (auto *path = dynamic_cast<const ExtrusionPath*>(entity))
        out.emplace_back(path, entity);
    else if (auto *loop = dynamic_cast<const ExtrusionLoop*>(entity))
        for (const ExtrusionPath &p : loop->paths) out.emplace_back(&p, entity);
    else if (auto *multi = dynamic_cast<const ExtrusionMultiPath*>(entity))
        for (const ExtrusionPath &p : multi->paths) out.emplace_back(&p, entity);
    else if (auto *collection = dynamic_cast<const ExtrusionEntityCollection*>(entity))
        for (const ExtrusionEntity *child : collection->entities) collect_paths(child, out);
}

void sample_path(const ExtrusionPath &path, double planar_z, int layer, int slot, double step,
                 int index, std::vector<Sample> &out)
{
    const Points3 &pts = path.polyline.points;
    auto z_of = [planar_z, &path](const Point3 &p) { return path.nonplanar_source ? unscale<double>(p.z()) : planar_z; };
    const double hw = 0.5 * double(path.width);
    double walked = 0.;
    for (size_t i = 0; i < pts.size(); ++ i) {
        const double x1 = unscale<double>(pts[i].x()), y1 = unscale<double>(pts[i].y()), z1 = z_of(pts[i]);
        if (i == 0) {
            out.push_back({ x1, y1, z1, hw, layer, slot, path.source_path_id, index, 0. });
            continue;
        }
        const double x0 = unscale<double>(pts[i-1].x()), y0 = unscale<double>(pts[i-1].y()), z0 = z_of(pts[i-1]);
        const double length = std::hypot(x1 - x0, y1 - y0);
        const double scaled_length = (pts[i].to_point() - pts[i-1].to_point()).cast<double>().norm();
        const int n = std::max(1, int(std::ceil(length / step)));
        for (int k = 1; k <= n; ++ k) {
            const double t = double(k) / n;
            out.push_back({ x0 + t * (x1 - x0), y0 + t * (y1 - y0), z0 + t * (z1 - z0), hw, layer, slot,
                            path.source_path_id, index, walked + t * scaled_length });
        }
        walked += scaled_length;
    }
}

bool closer(double dx, double dy, double limit)
{
    if (!(limit > 0.)) return false;
    const double d2 = dx * dx + dy * dy, l2 = limit * limit;
    if (d2 < l2 * (1. - 1e-12)) return true;
    if (d2 > l2 * (1. + 1e-12)) return false;
    return std::hypot(dx, dy) < limit;
}

struct SamplePos {
    double x, y, z, half_width;
};

class Grid {
public:
    Grid(double cell, double x_min, double y_min, double x_max, double y_max) :
        m_cell(cell),
        m_pow2([](double v) { int e = 0; return std::frexp(v, &e) == 0.5; }(cell)),
        m_inv_cell(m_pow2 ? 1. / cell : 0.),
        m_x0(index(x_min)), m_y0(index(y_min)),
        m_nx(std::max(1, index(x_max) - m_x0 + 1)), m_ny(std::max(1, index(y_max) - m_y0 + 1)),
        m_cells(size_t(m_nx) * size_t(m_ny)) {}
    void insert(int idx, double x, double y) { m_cells[slot(index(x), index(y))].push_back(idx); }
    template<typename F> void visit(double x, double y, double radius, F &&f) const {
        const int ix0 = std::max(index(x - radius), m_x0), ix1 = std::min(index(x + radius), m_x0 + m_nx - 1);
        const int iy0 = std::max(index(y - radius), m_y0), iy1 = std::min(index(y + radius), m_y0 + m_ny - 1);
        for (int ix = ix0; ix <= ix1; ++ ix) {
            const size_t base = size_t(ix - m_x0) * size_t(m_ny);
            for (int iy = iy0; iy <= iy1; ++ iy)
                for (int idx : m_cells[base + size_t(iy - m_y0)]) f(idx);
        }
    }
    template<typename Z> void sort_cells(Z &&z_of) {
        tbb::parallel_for(tbb::blocked_range<size_t>(0, m_cells.size(), 8), [&](const tbb::blocked_range<size_t> &range) {
            std::vector<std::pair<double, int>> keyed;
            for (size_t i = range.begin(); i < range.end(); ++i) {
                std::vector<int> &cell = m_cells[i];
                if (cell.size() < 2)
                    continue;
                keyed.clear();
                for (size_t k = 0; k < cell.size(); ++k)
                    keyed.emplace_back(z_of(cell[k]), int(k));
                std::sort(keyed.begin(), keyed.end());
                std::vector<int> sorted(cell.size());
                for (size_t k = 0; k < cell.size(); ++k)
                    sorted[k] = cell[size_t(keyed[k].second)];
                cell = std::move(sorted);
            }
        });
    }
    template<typename Z, typename F> void visit_z(double x, double y, double radius, double z_lo, double z_hi, Z &&z_of, F &&f) const {
        const int ix0 = std::max(index(x - radius), m_x0), ix1 = std::min(index(x + radius), m_x0 + m_nx - 1);
        const int iy0 = std::max(index(y - radius), m_y0), iy1 = std::min(index(y + radius), m_y0 + m_ny - 1);
        for (int ix = ix0; ix <= ix1; ++ ix) {
            const size_t base = size_t(ix - m_x0) * size_t(m_ny);
            for (int iy = iy0; iy <= iy1; ++ iy) {
                const std::vector<int> &cell = m_cells[base + size_t(iy - m_y0)];
                if (cell.empty() || z_of(cell.back()) <= z_lo) continue;
                auto it = std::upper_bound(cell.begin(), cell.end(), z_lo, [&z_of](double z, int idx) { return z < z_of(idx); });
                for (; it != cell.end() && z_of(*it) < z_hi; ++ it)
                    f(*it);
            }
        }
    }
    template<typename Z, typename F> bool visit_z_until(double x, double y, double radius, double z_lo, double z_hi, Z &&z_of, F &&f) const {
        const int ix0 = std::max(index(x - radius), m_x0), ix1 = std::min(index(x + radius), m_x0 + m_nx - 1);
        const int iy0 = std::max(index(y - radius), m_y0), iy1 = std::min(index(y + radius), m_y0 + m_ny - 1);
        for (int ix = ix0; ix <= ix1; ++ ix) {
            const size_t base = size_t(ix - m_x0) * size_t(m_ny);
            for (int iy = iy0; iy <= iy1; ++ iy) {
                const std::vector<int> &cell = m_cells[base + size_t(iy - m_y0)];
                if (cell.empty() || z_of(cell.back()) <= z_lo) continue;
                auto it = std::upper_bound(cell.begin(), cell.end(), z_lo, [&z_of](double z, int idx) { return z < z_of(idx); });
                for (; it != cell.end() && z_of(*it) < z_hi; ++ it)
                    if (f(*it)) return true;
            }
        }
        return false;
    }
    template<typename F> void visit_cells(double x, double y, double radius, F &&f) const {
        const int ix0 = std::max(index(x - radius), m_x0), ix1 = std::min(index(x + radius), m_x0 + m_nx - 1);
        const int iy0 = std::max(index(y - radius), m_y0), iy1 = std::min(index(y + radius), m_y0 + m_ny - 1);
        for (int ix = ix0; ix <= ix1; ++ ix) {
            const size_t base = size_t(ix - m_x0) * size_t(m_ny);
            for (int iy = iy0; iy <= iy1; ++ iy)
                f(base + size_t(iy - m_y0));
        }
    }
    template<typename F> void visit_cells_in(double x_lo, double y_lo, double x_hi, double y_hi, F &&f) const {
        const int ix0 = std::max(index(x_lo), m_x0), ix1 = std::min(index(x_hi), m_x0 + m_nx - 1);
        const int iy0 = std::max(index(y_lo), m_y0), iy1 = std::min(index(y_hi), m_y0 + m_ny - 1);
        for (int ix = ix0; ix <= ix1; ++ ix) {
            const size_t base = size_t(ix - m_x0) * size_t(m_ny);
            for (int iy = iy0; iy <= iy1; ++ iy)
                f(base + size_t(iy - m_y0));
        }
    }
    int    index(double v) const { return int(std::floor(m_pow2 ? v * m_inv_cell : v / m_cell)); }
    int    cell_slot(int ix, int iy) const {
        return ix < m_x0 || iy < m_y0 || ix >= m_x0 + m_nx || iy >= m_y0 + m_ny ? -1 : int(slot(ix, iy));
    }
    size_t cell_count() const { return m_cells.size(); }
    int    x0() const { return m_x0; }
    int    y0() const { return m_y0; }
    int    x1() const { return m_x0 + m_nx - 1; }
    int    y1() const { return m_y0 + m_ny - 1; }
private:
    size_t slot(int ix, int iy) const { return size_t(ix - m_x0) * size_t(m_ny) + size_t(iy - m_y0); }
    double m_cell;
    bool   m_pow2;
    double m_inv_cell;
    int    m_x0, m_y0, m_nx, m_ny;
    std::vector<std::vector<int>> m_cells;
};

std::string describe(const Sample &s, const char *what)
{
    std::ostringstream out;
    out.precision(4);
    out << what << " at X" << std::fixed << s.x << " Y" << s.y << " Z" << s.z << " (layer " << s.layer << ")";
    return out.str();
}

}
struct UnitKeyHash
{
    template<class T> static void mix(size_t &h, const T &v) { h ^= std::hash<T>{}(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); }
    template<class... Ts> size_t operator()(const std::tuple<Ts...> &t) const
    {
        size_t h = 0;
        std::apply([&h](const Ts &...v) { (mix(h, v), ...); }, t);
        return h;
    }
};

size_t nonplanar_plan_fingerprint(const PrintObject &object)
{
    size_t hash = 0;
    boost::hash_combine(hash, int(object.config().nonplanar_mode.value));
    boost::hash_combine(hash, object.config().nonplanar_curved_max_angle.value);
    boost::hash_combine(hash, object.config().layer_height.value);
    for (const Layer *layer : object.layers()) {
        boost::hash_combine(hash, layer->id());
        boost::hash_combine(hash, layer->print_z);
        for (const LayerRegion *layerm : layer->regions()) {
            std::vector<std::pair<const ExtrusionPath*, const ExtrusionEntity*>> paths;
            for (const ExtrusionEntity *entity : layerm->perimeters.entities) collect_paths(entity, paths);
            boost::hash_combine(hash, paths.size());
            for (const ExtrusionEntity *entity : layerm->fills.entities) collect_paths(entity, paths);
            boost::hash_combine(hash, paths.size());
            const ExtrusionEntity *unit = nullptr;
            for (const auto &[path, entity] : paths) {
                boost::hash_combine(hash, entity != unit);
                unit = entity;
                boost::hash_combine(hash, int(path->role()));
                boost::hash_combine(hash, path->width);
                boost::hash_combine(hash, path->nonplanar_source);
                boost::hash_combine(hash, path->distance_to_top);
                boost::hash_combine(hash, path->source_surface_id);
                boost::hash_combine(hash, path->polyline.points.size());
                for (const Point3 &p : path->polyline.points) {
                    boost::hash_combine(hash, p.x());
                    boost::hash_combine(hash, p.y());
                    boost::hash_combine(hash, p.z());
                }
            }
        }
    }
    return hash;
}

namespace {

std::string memo_bytes(const NonplanarPlanMemo &memo)
{
    std::string out;
    const auto put = [&out](const auto &v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); };
    put(memo.fingerprint);
    put(memo.model);
    put(uint64_t(memo.ids.size()));
    out.append(reinterpret_cast<const char *>(memo.ids.data()), memo.ids.size() * sizeof(uint64_t));
    const NonplanarDeferral &plan = memo.plan;
    for (size_t v : { plan.conformal_samples, plan.planar_samples, plan.deferred_samples, plan.deferred_paths, plan.cut_paths,
                      plan.refined_units, plan.advanced_paths })
        put(uint64_t(v));
    put(uint64_t(plan.layers.size()));
    for (const auto &layer : plan.layers) {
        put(uint64_t(layer.size()));
        for (const auto &[id, plans] : layer) {
            put(uint64_t(id));
            put(uint64_t(plans.size()));
            for (const NonplanarDeferral::PathPlan &p : plans) {
                for (const Point *pt : { &p.first, &p.second, &p.before_last, &p.last })
                    put(*pt);
                put(p.length);
                put(uint64_t(p.breaks.size()));
                for (const auto &[s, slot] : p.breaks) {
                    put(s);
                    put(slot);
                }
            }
        }
    }
    return out;
}

bool memo_from_bytes(const std::string &in, NonplanarPlanMemo &memo)
{
    size_t at = 0;
    bool   ok = true;
    const auto get = [&](auto &v) {
        if (!ok || in.size() - at < sizeof(v)) { ok = false; return; }
        std::memcpy(static_cast<void *>(&v), in.data() + at, sizeof(v));
        at += sizeof(v);
    };
    const auto count = [&](size_t each) {
        uint64_t n = 0;
        get(n);
        if (ok && (each == 0 ? n > in.size() : n > (in.size() - at) / each)) ok = false;
        return ok ? size_t(n) : size_t(0);
    };
    get(memo.fingerprint);
    get(memo.model);
    memo.ids.resize(count(sizeof(uint64_t)));
    for (uint64_t &id : memo.ids) get(id);
    NonplanarDeferral &plan = memo.plan;
    for (size_t *v : { &plan.conformal_samples, &plan.planar_samples, &plan.deferred_samples, &plan.deferred_paths, &plan.cut_paths,
                       &plan.refined_units, &plan.advanced_paths }) {
        uint64_t x = 0;
        get(x);
        *v = size_t(x);
    }
    plan.layers.resize(count(sizeof(uint64_t)));
    for (auto &layer : plan.layers) {
        const size_t ids = count(2 * sizeof(uint64_t));
        for (size_t i = 0; i < ids && ok; ++ i) {
            uint64_t id = 0;
            get(id);
            std::vector<NonplanarDeferral::PathPlan> &plans = layer[size_t(id)];
            plans.resize(count(4 * sizeof(Point) + sizeof(double) + sizeof(uint64_t)));
            for (NonplanarDeferral::PathPlan &p : plans) {
                for (Point *pt : { &p.first, &p.second, &p.before_last, &p.last })
                    get(*pt);
                get(p.length);
                p.breaks.resize(count(sizeof(double) + sizeof(int)));
                for (auto &[s, slot] : p.breaks) {
                    get(s);
                    get(slot);
                }
            }
        }
    }
    return ok && at == in.size();
}

}

NonplanarDeferral plan_nonplanar_deferral_reusing(const PrintObject &object, const NonplanarClearanceModel &model, size_t fingerprint)
{
    size_t key = 0;
    for (double v : { model.tip_radius_mm, model.contact_allowance_mm, model.safety_mm, model.bead_margin, model.sample_step })
        boost::hash_combine(key, v);
    for (const NonplanarClearanceModel::Ring &r : model.nozzle)
        for (double v : { r.bottom, r.radius })
            boost::hash_combine(key, v);
    for (const NonplanarClearanceModel::Box &b : model.boxes)
        for (double v : { b.bottom, b.x_min, b.x_max, b.y_min, b.y_max })
            boost::hash_combine(key, v);
    std::vector<uint64_t> ids;
    for (const Layer *layer : object.layers())
        for (const LayerRegion *layerm : layer->regions()) {
            std::vector<std::pair<const ExtrusionPath*, const ExtrusionEntity*>> paths;
            for (const ExtrusionEntity *entity : layerm->perimeters.entities) collect_paths(entity, paths);
            for (const ExtrusionEntity *entity : layerm->fills.entities) collect_paths(entity, paths);
            for (const auto &path : paths)
                ids.push_back(path.first->source_path_id);
        }
    std::shared_ptr<const NonplanarPlanMemo> &memo = object.m_tops_plan_memo;
    char kind[64];
    std::snprintf(kind, sizeof(kind), "plan.%016llx.%016llx", static_cast<unsigned long long>(fingerprint), static_cast<unsigned long long>(key));
    if (!(memo && memo->fingerprint == fingerprint && memo->model == key)) {
        std::string bytes;
        auto cached = std::make_shared<NonplanarPlanMemo>();
        if (Nonplanar::stage_cache_read(object.m_stage_cache_key, kind, bytes)) {
            if (memo_from_bytes(bytes, *cached) && cached->fingerprint == fingerprint && cached->model == key) {
                BOOST_LOG_TRIVIAL(info) << "Nonplanar deposition order: the stage cache holds the plan of these paths";
                memo = std::move(cached);
            } else
                BOOST_LOG_TRIVIAL(warning) << "Stage cache: an unreadable deposition plan; planning";
        }
    }
    if (memo && memo->fingerprint == fingerprint && memo->model == key && memo->ids.size() == ids.size()) {
        std::map<uint64_t, uint64_t> renumber, inverse;
        bool same = true;
        for (size_t i = 0; i < ids.size() && same; ++ i)
            same = renumber.emplace(memo->ids[i], ids[i]).first->second == ids[i] && inverse.emplace(ids[i], memo->ids[i]).first->second == memo->ids[i];
        if (same) {
            NonplanarDeferral plan = memo->plan;
            for (std::map<size_t, std::vector<NonplanarDeferral::PathPlan>> &layer : plan.layers) {
                std::map<size_t, std::vector<NonplanarDeferral::PathPlan>> renumbered;
                for (auto &[id, plans] : layer) {
                    const auto it = renumber.find(id);
                    if (it == renumber.end()) { same = false; break; }
                    renumbered.emplace(it->second, std::move(plans));
                }
                layer = std::move(renumbered);
            }
            if (same) {
                BOOST_LOG_TRIVIAL(info) << "Nonplanar deposition order: the paths plan as the last export's; its plan reused";
                return plan;
            }
        }
    }
    NonplanarDeferral plan = plan_nonplanar_deferral(object, model);
    memo = std::make_shared<const NonplanarPlanMemo>(NonplanarPlanMemo{ fingerprint, key, std::move(ids), plan });
    Nonplanar::stage_cache_write(object.m_stage_cache_key, kind, memo_bytes(*memo));
    return plan;
}

NonplanarDeferral plan_nonplanar_deferral(const PrintObject &object, const NonplanarClearanceModel &model)
{
    NonplanarDeferral result;
    const PrintBase *print = object.print();
    auto throw_if_canceled = [print]() {
        if (print != nullptr && print->canceled())
            throw CanceledException();
    };
    const auto layers = object.layers();
    size_t layer_slots = 0;
    for (const Layer *layer : layers)
        layer_slots = std::max(layer_slots, layer->id() + 1);
    result.layers.assign(layer_slots, {});

    std::vector<Sample> conformal;
    std::vector<std::tuple<const ExtrusionPath*, const ExtrusionEntity*, int, double>> planar_paths;
    struct Sampled { const ExtrusionPath *path; const ExtrusionEntity *entity; int layer; };
    std::vector<Sampled> sampled;
    for (const Layer *layer : layers) {
        const int lid = int(layer->id());
        for (const LayerRegion *layerm : layer->regions()) {
            std::vector<std::pair<const ExtrusionPath*, const ExtrusionEntity*>> paths;
            for (const ExtrusionEntity *entity : layerm->perimeters.entities) collect_paths(entity, paths);
            for (const ExtrusionEntity *entity : layerm->fills.entities) collect_paths(entity, paths);
            for (const auto &[path, unit] : paths) {
                if (path->role() == erIroning || path->polyline.points.empty())
                    continue;
                if (path->nonplanar_source)
                {
                    sample_path(*path, layer->print_z, lid, 2 * lid, model.sample_step, int(sampled.size()), conformal);
                    sampled.push_back({ path, unit, lid });
                }
                else
                    planar_paths.emplace_back(path, unit, lid, layer->print_z);
            }
        }
    }
    if (conformal.empty())
        return result;

    struct Model : NonplanarClearanceModel {
        std::vector<Ring> ring_list, active;
        std::vector<Box> by_bottom;
        std::vector<double> box_floors;
    };
    Model m_model;
    static_cast<NonplanarClearanceModel&>(m_model) = model;
    m_model.ring_list = model.rings();
    for (const NonplanarClearanceModel::Ring &r : m_model.ring_list)
        m_model.active.push_back({ r.bottom - model.safety_mm + model.contact_tolerance, r.radius });
    std::sort(m_model.active.begin(), m_model.active.end(), [](const auto &a, const auto &b) { return a.bottom < b.bottom; });
    for (size_t i = 1; i < m_model.active.size(); ++ i)
        m_model.active[i].radius = std::max(m_model.active[i].radius, m_model.active[i - 1].radius);
    m_model.by_bottom.assign(model.boxes.begin(), model.boxes.end());
    std::stable_sort(m_model.by_bottom.begin(), m_model.by_bottom.end(), [](const auto &a, const auto &b) { return a.bottom < b.bottom; });
    for (const NonplanarClearanceModel::Box &b : m_model.by_bottom)
        m_model.box_floors.push_back(b.bottom - model.safety_mm + model.contact_tolerance);
    double min_bottom = std::numeric_limits<double>::max();
    double ring_reach = 0., box_reach = 0.;
    for (const NonplanarClearanceModel::Ring &r : m_model.ring_list) {
        min_bottom = std::min(min_bottom, r.bottom);
        ring_reach = std::max(ring_reach, r.radius);
    }
    for (const NonplanarClearanceModel::Box &b : model.boxes) {
        min_bottom = std::min(min_bottom, b.bottom);
        box_reach = std::max({ box_reach, std::abs(b.x_min), std::abs(b.x_max), std::abs(b.y_min), std::abs(b.y_max) });
    }
    const double threshold = min_bottom - model.safety_mm + model.contact_tolerance;
    auto blocks_pos = [&m_model](const SamplePos &m, const SamplePos &t, bool tolerant = false) {
        const double dz = m.z - t.z - (tolerant ? m_model.safety_mm + 0.001 : 0.);
        const double grow = m.half_width + m_model.bead_margin + (tolerant ? 0. : m_model.safety_mm + m_model.sample_step);
        const double rx = m.x - t.x, ry = m.y - t.y;
        if (!m_model.active.empty() && dz > m_model.active.front().bottom) {
            const double lim_max = m_model.active.back().radius + grow;
            if (rx * rx + ry * ry <= lim_max * lim_max * (1. + 1e-11)) {
                const NonplanarClearanceModel::Ring *widest = &m_model.active.front();
                for (size_t i = 1; i < m_model.active.size(); ++i) {
                    if (!(dz > m_model.active[i].bottom)) break;
                    widest = &m_model.active[i];
                }
                if (closer(rx, ry, widest->radius + grow))
                    return true;
            }
        }
        for (size_t i = 0; i < m_model.by_bottom.size() && dz > m_model.box_floors[i]; ++ i) {
            const NonplanarClearanceModel::Box &b = m_model.by_bottom[i];
            if (rx > b.x_min - grow && rx < b.x_max + grow && ry > b.y_min - grow && ry < b.y_max + grow)
                return true;
        }
        return false;
    };
    auto blocks = [&blocks_pos](const Sample &m, const Sample &t, bool tolerant = false) {
        return blocks_pos({ m.x, m.y, m.z, m.half_width }, { t.x, t.y, t.z, t.half_width }, tolerant);
    };

    double zmin = std::numeric_limits<double>::max();
    double zmax_conformal = std::numeric_limits<double>::lowest();
    BoundingBoxf bbox;
    for (const Sample &c : conformal) {
        zmin = std::min(zmin, c.z);
        zmax_conformal = std::max(zmax_conformal, c.z);
        bbox.merge(Vec2d(c.x, c.y));
    }
    bbox.offset(box_reach + ring_reach + 1.);

    std::vector<Sample> planar;
    double zmax = zmin;
    for (const auto &[path, unit, lid, z] : planar_paths) {
        throw_if_canceled();
        if (z <= zmin + threshold)
            continue;
        const size_t first = planar.size();
        sample_path(*path, z, lid, 2 * lid, model.sample_step, int(sampled.size()), planar);
        bool inside = false;
        for (size_t i = first; i < planar.size() && ! inside; ++ i)
            inside = bbox.contains(Vec2d(planar[i].x, planar[i].y));
        if (! inside)
            planar.resize(first);
        else {
            sampled.push_back({ path, unit, lid });
            zmax = std::max(zmax, z);
        }
    }
    result.conformal_samples = conformal.size();
    result.planar_samples    = planar.size();

    std::vector<Sample> all = std::move(planar);
    const size_t first_conformal = all.size();
    all.insert(all.end(), conformal.begin(), conformal.end());
    std::vector<SamplePos> pos(all.size());
    std::vector<int> base(all.size());
    int max_layer = 0;
    double max_half_width = 0.;
    for (size_t i = 0; i < all.size(); ++ i) {
        pos[i] = { all[i].x, all[i].y, all[i].z, all[i].half_width };
        base[i] = all[i].slot;
        max_half_width = std::max(max_half_width, all[i].half_width);
        max_layer = std::max(max_layer, all[i].layer);
        zmax = std::max(zmax, all[i].z);
    }
    for (const Layer *layer : layers)
        max_layer = std::max(max_layer, int(layer->id()));

    double sx_min = 0., sy_min = 0., sx_max = 0., sy_max = 0.;
    for (size_t i = 0; i < all.size(); ++ i) {
        sx_min = i == 0 ? all[i].x : std::min(sx_min, all[i].x); sx_max = i == 0 ? all[i].x : std::max(sx_max, all[i].x);
        sy_min = i == 0 ? all[i].y : std::min(sy_min, all[i].y); sy_max = i == 0 ? all[i].y : std::max(sy_max, all[i].y);
    }
    constexpr double fine_cell = 0.5;
    Grid grid(fine_cell, sx_min, sy_min, sx_max, sy_max);
    std::vector<double> fine_zmax(grid.cell_count(), -std::numeric_limits<double>::max());
    for (int i = 0; i < int(all.size()); ++i) {
        grid.insert(i, all[i].x, all[i].y);
        const size_t cell = size_t(grid.cell_slot(grid.index(all[i].x), grid.index(all[i].y)));
        fine_zmax[cell] = std::max(fine_zmax[cell], all[i].z);
    }
    auto z_of = [&pos](int i) { return pos[size_t(i)].z; };
    grid.sort_cells(z_of);
    double block_dz_min = std::numeric_limits<double>::max();
    for (const NonplanarClearanceModel::Ring &r : m_model.ring_list)
        block_dz_min = std::min(block_dz_min, r.bottom - m_model.safety_mm + m_model.contact_tolerance);
    for (const NonplanarClearanceModel::Box &b : m_model.boxes)
        block_dz_min = std::min(block_dz_min, b.bottom - m_model.safety_mm + m_model.contact_tolerance);
    block_dz_min -= 1e-6;

    constexpr double coarse_cell = 2.;
    Grid coarse(coarse_cell, sx_min, sy_min, sx_max, sy_max);
    auto coarse_key = [&coarse](double x, double y) { return coarse.cell_slot(coarse.index(x), coarse.index(y)); };
    std::vector<double> coarse_zmax(coarse.cell_count(), -std::numeric_limits<double>::max());
    std::vector<char>   coarse_used(coarse.cell_count(), 0);
    for (int i = 0; i < int(all.size()); ++ i) {
        coarse.insert(i, all[i].x, all[i].y);
        if (i + 1 == int(all.size()))
            coarse.sort_cells(z_of);
        const int k = coarse_key(all[i].x, all[i].y);
        coarse_zmax[size_t(k)] = coarse_used[size_t(k)] ? std::max(coarse_zmax[size_t(k)], all[i].z) : all[i].z;
        coarse_used[size_t(k)] = 1;
    }
    std::vector<NonplanarClearanceModel::Box> boxes_by_bottom(model.boxes.begin(), model.boxes.end());
    std::stable_sort(boxes_by_bottom.begin(), boxes_by_bottom.end(),
        [](const NonplanarClearanceModel::Box &a, const NonplanarClearanceModel::Box &b) { return a.bottom < b.bottom; });
    const double full_ring_reach = ring_reach + 0.5 + model.sample_step;
    std::vector<double> local_top(grid.cell_count(), -std::numeric_limits<double>::max());
    tbb::parallel_for(grid.x0(), grid.x1() + 1, [&](int ix) {
        for (int iy = grid.y0(); iy <= grid.y1(); ++iy) {
            const size_t cell = size_t(grid.cell_slot(ix, iy));
            if (fine_zmax[cell] == -std::numeric_limits<double>::max()) continue;
            double top = -std::numeric_limits<double>::max();
            grid.visit_cells((ix + 0.5) * fine_cell, (iy + 0.5) * fine_cell, full_ring_reach + 0.5 * fine_cell + 1e-6,
                [&](size_t k) { top = std::max(top, fine_zmax[k]); });
            local_top[cell] = top;
        }
    });
    auto reach = [&](int t, double material_top = std::numeric_limits<double>::max()) {
        const Sample &tool = all[size_t(t)];
        if (std::min(zmax, material_top) - tool.z <= threshold) return 0.;
        const double full = full_ring_reach;
        const size_t cell = size_t(grid.cell_slot(grid.index(tool.x), grid.index(tool.y)));
        const double dz = std::min(local_top[cell], material_top) - tool.z;
        if (!boxes_by_bottom.empty() && dz > boxes_by_bottom.front().bottom - model.safety_mm + model.contact_tolerance) return full;
        const double pad = std::max(0.5 + model.sample_step,
            max_half_width + model.bead_margin + model.safety_mm + model.sample_step);
        double radius = 0.;
        for (const auto &ring : m_model.ring_list)
            if (dz > ring.bottom - model.safety_mm + model.contact_tolerance) radius = std::max(radius, ring.radius + pad);
        return std::min(full, radius);
    };
    double box_x_min = 0., box_x_max = 0., box_y_min = 0., box_y_max = 0.;
    for (const NonplanarClearanceModel::Box &b : model.boxes) {
        box_x_min = std::min(box_x_min, b.x_min); box_x_max = std::max(box_x_max, b.x_max);
        box_y_min = std::min(box_y_min, b.y_min); box_y_max = std::max(box_y_max, b.y_max);
    }
    struct BoxReach { double floor; int x0, x1, y0, y1; };
    auto boxes_around = [&](const Sample &s0) {
        boost::container::small_vector<BoxReach, 16> out;
        for (const NonplanarClearanceModel::Box &b : boxes_by_bottom)
            out.push_back({ s0.z + b.bottom - model.safety_mm + model.contact_tolerance,
                            coarse.index(s0.x + b.x_min - 0.5), coarse.index(s0.x + b.x_max + 0.5),
                            coarse.index(s0.y + b.y_min - 0.5), coarse.index(s0.y + b.y_max + 0.5) });
        return out;
    };
    auto covers = [](const auto &boxes, int cx, int cy, double top) {
        for (const BoxReach &b : boxes) {
            if (top <= b.floor)
                break;
            if (cx >= b.x0 && cx <= b.x1 && cy >= b.y0 && cy <= b.y1)
                return true;
        }
        return false;
    };
    auto visit_boxes = [&](int t, auto &&f) {
        if (model.boxes.empty())
            return;
        const Sample &s0 = all[t];
        double lowest_floor = std::numeric_limits<double>::max();
        for (const NonplanarClearanceModel::Box &b : model.boxes)
            lowest_floor = std::min(lowest_floor, s0.z + b.bottom - model.safety_mm + model.contact_tolerance);
        if (zmax <= lowest_floor)
            return;
        const auto boxes = boxes_around(s0);
        const int cx_hi = std::min(coarse.index(s0.x + box_x_max + 0.5), coarse.x1()), cy_hi = std::min(coarse.index(s0.y + box_y_max + 0.5), coarse.y1());
        for (int cx = std::max(coarse.index(s0.x + box_x_min - 0.5), coarse.x0()); cx <= cx_hi; ++ cx)
            for (int cy = std::max(coarse.index(s0.y + box_y_min - 0.5), coarse.y0()); cy <= cy_hi; ++ cy) {
                const int k = coarse.cell_slot(cx, cy);
                if (! coarse_used[size_t(k)] || coarse_zmax[size_t(k)] <= lowest_floor)
                    continue;
                if (covers(boxes, cx, cy, coarse_zmax[size_t(k)]))
                    coarse.visit_z((cx + 0.5) * coarse_cell, (cy + 0.5) * coarse_cell, 0., s0.z + block_dz_min, std::numeric_limits<double>::max(), z_of, f);
            }
    };
    auto i_is_conformal = [&](int i) { return size_t(i) >= first_conformal; };

    constexpr double edge_band = 1.5;
    constexpr int    max_level = 4;
    std::vector<int> edge_level(all.size(), 0);
    auto chunk_length = [](int l) { return l <= 1 ? 1e30 : scaled<double>(l == 2 ? 1. : l == 3 ? 0.25 : 0.01); };
    std::vector<int> earliest(all.size());
    bool banded = false;
    auto compute_earliest = [&]() {
        std::vector<std::pair<double, int>> tops;
        for (const Layer *layer : layers)
            tops.emplace_back(layer->print_z, int(layer->id()));
        std::sort(tops.begin(), tops.end());
        for (size_t i = 0; i < all.size(); ++ i) {
            earliest[i] = base[i];
            const ExtrusionPath &path = *sampled[size_t(all[i].path)].path;
            if (! banded || ! path.nonplanar_source || path.distance_to_top < 0.001f)
                continue;
            auto it = std::upper_bound(tops.begin(), tops.end(), std::make_pair(all[i].z + 0.03, std::numeric_limits<int>::max()));
            if (it != tops.begin())
                earliest[i] = std::min(base[i], 2 * std::prev(it)->second + 1);
        }
        for (size_t i = 0; i < all.size(); ++ i) {
            const ExtrusionPath &path = *sampled[size_t(all[i].path)].path;
            if (! path.nonplanar_source || path.distance_to_top < 0.001f)
                continue;
            double top = all[i].z;
            if (i > 0 && all[i - 1].path == all[i].path)
                top = std::max(top, 0.5 * (all[i - 1].z + all[i].z));
            if (i + 1 < all.size() && all[i + 1].path == all[i].path)
                top = std::max(top, 0.5 * (all[i].z + all[i + 1].z));
            auto it = std::lower_bound(tops.begin(), tops.end(), std::make_pair(top - 5e-4, std::numeric_limits<int>::min()));
            if (it != tops.begin())
                earliest[i] = std::max(earliest[i], 2 * std::prev(it)->second);
        }
    };
    compute_earliest();
    std::vector<std::pair<size_t, size_t>> spans;
    std::vector<char> path_has_edge(sampled.size(), 0);
    std::vector<int> span_group;
    int span_groups = 0;
    auto make_spans = [&]() {
        spans.clear();
        for (size_t i = 0; i < all.size();) {
            size_t j = i + 1;
            while (j < all.size() && all[j].path == all[i].path && earliest[j] == earliest[i]) ++j;
            spans.emplace_back(i, j);
            i = j;
        }
        std::unordered_map<std::tuple<int, int, long, int>, int, UnitKeyHash> shells;
        std::unordered_map<const void*, int> entities;
        span_group.clear();
        span_groups = 0;
        for (const auto &[first, last] : spans) {
            const Sampled &src = sampled[size_t(all[first].path)];
            const int group = src.path->nonplanar_source
                ? shells.try_emplace(std::make_tuple(src.layer, src.path->source_surface_id,
                    std::lround(src.path->distance_to_top * 1000.f), earliest[first]), span_groups).first->second
                : entities.try_emplace(src.entity, span_groups).first->second;
            span_groups += group == span_groups;
            span_group.push_back(group);
        }
    };
    make_spans();
    const bool verify_dependents = research_switch("NONPLANAR_PLAN_VERIFY") != nullptr;
    std::vector<int> unit_of(all.size());
    std::vector<double> unit_zmin, unit_zmax;
    std::vector<std::vector<int>> members;
    std::vector<BoundingBoxf3> unit_bounds;
    auto visit_followers = [&](int t, auto &&wanted, auto &&found, bool with_boxes = true) {
        const Sample &s0 = all[size_t(t)];
        auto check = [&](int m) {
            if (m != t && wanted(m) && blocks(all[size_t(m)], s0))
                found(m);
        };
        const double r = reach(t);
        if (r > 0)
            grid.visit_z(s0.x, s0.y, r, s0.z + block_dz_min, std::numeric_limits<double>::max(), z_of, check);
        if (with_boxes)
            visit_boxes(t, check);
        grid.visit_z(s0.x, s0.y, 2. * s0.half_width, s0.z + 0.1 - 1e-6, s0.z + 0.35 + 1e-6, z_of, [&](int r2) {
            const Sample &s1 = all[size_t(r2)];
            if (r2 != t && wanted(r2) && s1.z - s0.z > 0.1 && s1.z - s0.z < 0.35 &&
                closer(s1.x - s0.x, s1.y - s0.y, 0.5 * (s1.half_width + s0.half_width)))
                found(r2);
        });
    };
    std::vector<int> collected_for;
    struct CellGroup { int front; double zmax, zmin; int begin, end; };
    struct CellIndex { std::vector<int> cell_of, begin; std::vector<char> touched; };
    std::vector<std::vector<CellGroup>> cell_groups(coarse.cell_count());
    std::vector<int> cell_samples;
    std::vector<std::vector<CellGroup>> fine_groups(grid.cell_count());
    std::vector<int> fine_samples;
    CellIndex coarse_index, fine_index;
    std::vector<int> by_height(all.size());
    std::vector<uint32_t> height_rank(all.size());
    {
        std::vector<std::pair<double, int>> keyed(pos.size());
        for (size_t i = 0; i < pos.size(); ++ i)
            keyed[i] = { -pos[i].z, int(i) };
        tbb::parallel_sort(keyed.begin(), keyed.end());
        for (size_t i = 0; i < by_height.size(); ++ i) {
            by_height[i] = keyed[i].second;
            height_rank[size_t(by_height[i])] = uint32_t(i);
        }
    }

    auto collect_box_dependents = [&](int t, int u, std::vector<int> &out, const std::vector<char> *only, double material_top, std::vector<int> &marker, int call) {
        if (boxes_by_bottom.empty())
            return;
        const SamplePos &s0 = pos[size_t(t)];
        const double lowest_floor = s0.z + boxes_by_bottom.front().bottom - model.safety_mm + model.contact_tolerance;
        if (material_top <= lowest_floor)
            return;
        const int cx_lo = std::max(coarse.index(s0.x + box_x_min - 0.5), coarse.x0());
        const int cx_hi = std::min(coarse.index(s0.x + box_x_max + 0.5), coarse.x1());
        const int cy_lo = std::max(coarse.index(s0.y + box_y_min - 0.5), coarse.y0());
        const int cy_hi = std::min(coarse.index(s0.y + box_y_max + 0.5), coarse.y1());
        if (cx_lo > cx_hi || cy_lo > cy_hi)
            return;
        struct BoxSpan { int x0, x1, y0, y1; double floor; };
        const size_t nb = boxes_by_bottom.size();
        std::array<BoxSpan, 64> stack_spans;
        std::vector<BoxSpan> heap_spans;
        BoxSpan *spans_ptr = nb <= stack_spans.size() ? stack_spans.data() : (heap_spans.resize(nb), heap_spans.data());
        size_t active_nb = 0;
        for (size_t i = 0; i < nb; ++i) {
            const NonplanarClearanceModel::Box &b = boxes_by_bottom[i];
            const double fl = s0.z + b.bottom - model.safety_mm + model.contact_tolerance;
            if (material_top <= fl) break;
            spans_ptr[active_nb++] = {
                coarse.index(s0.x + b.x_min - 0.5), coarse.index(s0.x + b.x_max + 0.5),
                coarse.index(s0.y + b.y_min - 0.5), coarse.index(s0.y + b.y_max + 0.5), fl
            };
        }
        if (active_nb == 0)
            return;
        const double unit_floor = unit_zmin[size_t(u)] + boxes_by_bottom.front().bottom - model.safety_mm + model.contact_tolerance;
        const double s0_z_block = s0.z + block_dz_min;
        const size_t stamp_base = unit_zmin.size() + fine_groups.size();
        for (int cx = cx_lo; cx <= cx_hi; ++cx)
            for (int cy = cy_lo; cy <= cy_hi; ++cy) {
                const int key = coarse.cell_slot(cx, cy);
                if (key < 0) continue;
                const auto &groups = cell_groups[size_t(key)];
                if (groups.empty() || coarse_zmax[size_t(key)] <= lowest_floor)
                    continue;
                const size_t stamp = stamp_base + size_t(key);
                if (!verify_dependents && marker[stamp] == call) continue;
                const double cell_zmax = coarse_zmax[size_t(key)];
                double min_cover_floor = std::numeric_limits<double>::max();
                for (size_t bi = 0; bi < active_nb; ++bi) {
                    const BoxSpan &bs = spans_ptr[bi];
                    if (cell_zmax <= bs.floor) break;
                    if (cx >= bs.x0 && cx <= bs.x1 && cy >= bs.y0 && cy <= bs.y1) {
                        min_cover_floor = bs.floor;
                        break;
                    }
                }
                if (min_cover_floor == std::numeric_limits<double>::max()) continue;
                bool complete = true;
                for (const CellGroup &g : groups) {
                    if (g.zmax <= unit_floor) continue;
                    const int v = unit_of[size_t(g.front)];
                    if (v == u || marker[size_t(v)] == u || (only != nullptr && !(*only)[size_t(v)]))
                        continue;
                    if (g.zmax <= min_cover_floor) { complete = false; continue; }
                    for (int k = g.begin; k < g.end; ++k) {
                        const int m = cell_samples[size_t(k)];
                        if (pos[size_t(m)].z <= s0_z_block) break;
                        if (m != t && blocks_pos(pos[size_t(m)], s0)) {
                            marker[size_t(v)] = u;
                            out.push_back(v);
                            break;
                        }
                    }
                    complete &= marker[size_t(v)] == u;
                }
                if (complete && !verify_dependents) marker[stamp] = call;
            }
    };
    const double far_pad = max_half_width + model.bead_margin + model.safety_mm + model.sample_step + 1e-3;
    const Vec2d far_min(std::min(box_x_min, -ring_reach) - far_pad, std::min(box_y_min, -ring_reach) - far_pad);
    const Vec2d far_max(std::max(box_x_max, ring_reach) + far_pad, std::max(box_y_max, ring_reach) + far_pad);
    const double far_bottom = std::min(min_bottom - model.safety_mm, 0.1) - 1e-3;
    auto bound_unit = [&](int unit) -> const BoundingBoxf3& {
        BoundingBoxf3 &bounds = unit_bounds[size_t(unit)];
        if (!bounds.defined)
            for (int m : members[size_t(unit)])
                bounds.merge(Vec3d(pos[size_t(m)].x, pos[size_t(m)].y, pos[size_t(m)].z));
        return bounds;
    };
    struct UnitSlice { int begin = 0, end = 0; double zmax = -std::numeric_limits<double>::max(), zmin = std::numeric_limits<double>::max(); };
    struct UnitGrid {
        int fx0 = 0, fx1 = -1, fy0 = 0, fy1 = -1, fny = 0;
        int cx0 = 0, cx1 = -1, cy0 = 0, cy1 = -1, cny = 0;
        std::vector<UnitSlice> fine, coarse_u;
        bool small = false;
    };
    auto build_unit_grid = [&](int unit, bool need_coarse) {
        UnitGrid ug;
        if (members[size_t(unit)].size() <= 32) {
            ug.small = true;
            return ug;
        }
        const BoundingBoxf3 &bounds = bound_unit(unit);
        const int front = members[size_t(unit)].front();
        ug.fx0 = std::max(grid.index(bounds.min.x()), grid.x0());
        ug.fx1 = std::min(grid.index(bounds.max.x()), grid.x1());
        ug.fy0 = std::max(grid.index(bounds.min.y()), grid.y0());
        ug.fy1 = std::min(grid.index(bounds.max.y()), grid.y1());
        ug.fny = std::max(0, ug.fy1 - ug.fy0 + 1);
        if (ug.fx0 <= ug.fx1 && ug.fny > 0) {
            ug.fine.resize(size_t(ug.fx1 - ug.fx0 + 1) * size_t(ug.fny));
            for (int ix = ug.fx0; ix <= ug.fx1; ++ix)
                for (int iy = ug.fy0; iy <= ug.fy1; ++iy) {
                    const auto &groups = fine_groups[size_t(grid.cell_slot(ix, iy))];
                    const auto g = std::lower_bound(groups.begin(), groups.end(), front,
                        [](const CellGroup &a, int f) { return a.front < f; });
                    if (g != groups.end() && g->front == front)
                        ug.fine[size_t(ix - ug.fx0) * size_t(ug.fny) + size_t(iy - ug.fy0)] = { g->begin, g->end, g->zmax, g->zmin };
                }
        }
        if (need_coarse && !boxes_by_bottom.empty()) {
            ug.cx0 = std::max(coarse.index(bounds.min.x()), coarse.x0());
            ug.cx1 = std::min(coarse.index(bounds.max.x()), coarse.x1());
            ug.cy0 = std::max(coarse.index(bounds.min.y()), coarse.y0());
            ug.cy1 = std::min(coarse.index(bounds.max.y()), coarse.y1());
            ug.cny = std::max(0, ug.cy1 - ug.cy0 + 1);
            if (ug.cx0 <= ug.cx1 && ug.cny > 0) {
                ug.coarse_u.resize(size_t(ug.cx1 - ug.cx0 + 1) * size_t(ug.cny));
                for (int ix = ug.cx0; ix <= ug.cx1; ++ix)
                    for (int iy = ug.cy0; iy <= ug.cy1; ++iy) {
                        const auto &groups = cell_groups[size_t(coarse.cell_slot(ix, iy))];
                        const auto g = std::lower_bound(groups.begin(), groups.end(), front,
                            [](const CellGroup &a, int f) { return a.front < f; });
                        if (g != groups.end() && g->front == front)
                            ug.coarse_u[size_t(ix - ug.cx0) * size_t(ug.cny) + size_t(iy - ug.cy0)] = { g->begin, g->end, g->zmax, g->zmin };
                    }
            }
        }
        return ug;
    };
    auto visit_unit_followers = [&](int t, int unit, const UnitGrid &ug, auto &&extra, auto &&found, bool stop_on_first = false) {
        const SamplePos &s0 = pos[size_t(t)];
        const BoundingBoxf3 &bounds = unit_bounds[size_t(unit)];
        const double dx = std::max({bounds.min.x() - s0.x, s0.x - bounds.max.x(), 0.});
        const double dy = std::max({bounds.min.y() - s0.y, s0.y - bounds.max.y(), 0.});
        const double d2_box = dx * dx + dy * dy;
        const double dz = bounds.max.z() - s0.z;
        const double grow = max_half_width + model.bead_margin + model.safety_mm + model.sample_step;
        bool possible = dz > 0.1 && bounds.min.z() - s0.z < 0.35 && d2_box < sqr(max_half_width + 1e-6);
        if (!possible) {
            for (const auto &ring : m_model.ring_list)
                if (dz > ring.bottom - model.safety_mm + model.contact_tolerance && d2_box < sqr(ring.radius + grow + 1e-6)) {
                    possible = true;
                    break;
                }
        }
        if (!possible) {
            for (const auto &box : model.boxes)
                if (dz > box.bottom - model.safety_mm + model.contact_tolerance &&
                    bounds.max.x() > s0.x + box.x_min - grow - 1e-6 && bounds.min.x() < s0.x + box.x_max + grow + 1e-6 &&
                    bounds.max.y() > s0.y + box.y_min - grow - 1e-6 && bounds.min.y() < s0.y + box.y_max + grow + 1e-6) {
                    possible = true;
                    break;
                }
        }
        if (!possible) return;
        if (ug.small) {
            for (int m : members[size_t(unit)]) {
                if (m == t || !extra(m)) continue;
                const SamplePos &s1 = pos[size_t(m)];
                const double mdz = s1.z - s0.z;
                if ((mdz > block_dz_min && blocks_pos(s1, s0)) ||
                    (mdz > 0.1 && mdz < 0.35 && closer(s1.x - s0.x, s1.y - s0.y, 0.5 * (s1.half_width + s0.half_width)))) {
                    found(m);
                    if (stop_on_first) return;
                }
            }
            return;
        }
        bool stopped = false;
        const double s0_z_block = s0.z + block_dz_min;
        const double r = reach(t);
        if (r > 0. && !ug.fine.empty()) {
            const int ix0 = std::max(grid.index(s0.x - r), ug.fx0), ix1 = std::min(grid.index(s0.x + r), ug.fx1);
            const int iy0 = std::max(grid.index(s0.y - r), ug.fy0), iy1 = std::min(grid.index(s0.y + r), ug.fy1);
            for (int ix = ix0; ix <= ix1 && !stopped; ++ix) {
                const size_t base = size_t(ix - ug.fx0) * size_t(ug.fny);
                for (int iy = iy0; iy <= iy1 && !stopped; ++iy) {
                    const UnitSlice &sl = ug.fine[base + size_t(iy - ug.fy0)];
                    if (sl.begin == sl.end || sl.zmax <= s0_z_block) continue;
                    for (int k = sl.begin; k < sl.end; ++k) {
                        const int m = fine_samples[size_t(k)];
                        if (pos[size_t(m)].z <= s0_z_block) break;
                        if (m != t && extra(m) && blocks_pos(pos[size_t(m)], s0)) {
                            found(m);
                            if (stop_on_first) { stopped = true; break; }
                        }
                    }
                }
            }
        }
        if (!stopped && !ug.coarse_u.empty()) {
            const double z_shift = s0.z - model.safety_mm + model.contact_tolerance;
            const double lowest_floor = z_shift + boxes_by_bottom.front().bottom;
            if (bounds.max.z() > lowest_floor) {
                const int cx_lo = std::max(coarse.index(s0.x + box_x_min - 0.5), ug.cx0);
                const int cx_hi = std::min(coarse.index(s0.x + box_x_max + 0.5), ug.cx1);
                const int cy_lo = std::max(coarse.index(s0.y + box_y_min - 0.5), ug.cy0);
                const int cy_hi = std::min(coarse.index(s0.y + box_y_max + 0.5), ug.cy1);
                if (cx_lo <= cx_hi && cy_lo <= cy_hi) {
                    struct BoxSpan { int x0, x1, y0, y1; double floor; };
                    const size_t nb = boxes_by_bottom.size();
                    std::array<BoxSpan, 64> stack_spans;
                    std::vector<BoxSpan> heap_spans;
                    BoxSpan *spans_ptr = nb <= stack_spans.size() ? stack_spans.data() : (heap_spans.resize(nb), heap_spans.data());
                    size_t active_nb = 0;
                    for (size_t i = 0; i < nb; ++i) {
                        const NonplanarClearanceModel::Box &b = boxes_by_bottom[i];
                        const double fl = z_shift + b.bottom;
                        if (bounds.max.z() <= fl) break;
                        spans_ptr[active_nb++] = {
                            coarse.index(s0.x + b.x_min - 0.5), coarse.index(s0.x + b.x_max + 0.5),
                            coarse.index(s0.y + b.y_min - 0.5), coarse.index(s0.y + b.y_max + 0.5), fl
                        };
                    }
                    for (int cx = cx_lo; cx <= cx_hi && !stopped; ++cx) {
                        const size_t base = size_t(cx - ug.cx0) * size_t(ug.cny);
                        for (int cy = cy_lo; cy <= cy_hi && !stopped; ++cy) {
                            const UnitSlice &sl = ug.coarse_u[base + size_t(cy - ug.cy0)];
                            if (sl.begin == sl.end || sl.zmax <= lowest_floor) continue;
                            bool covered = false;
                            for (size_t bi = 0; bi < active_nb; ++bi) {
                                const BoxSpan &bs = spans_ptr[bi];
                                if (sl.zmax <= bs.floor) break;
                                if (cx >= bs.x0 && cx <= bs.x1 && cy >= bs.y0 && cy <= bs.y1) { covered = true; break; }
                            }
                            if (!covered) continue;
                            for (int k = sl.begin; k < sl.end; ++k) {
                                const int m = cell_samples[size_t(k)];
                                if (pos[size_t(m)].z <= s0_z_block) break;
                                if (m != t && extra(m) && blocks_pos(pos[size_t(m)], s0)) {
                                    found(m);
                                    if (stop_on_first) { stopped = true; break; }
                                }
                            }
                        }
                    }
                }
            }
        }
        if (!stopped && !ug.fine.empty()) {
            const double sr = 2. * s0.half_width;
            const double z_lo = s0.z + 0.1 - 1e-6, z_hi = s0.z + 0.35 + 1e-6;
            const int ix0 = std::max(grid.index(s0.x - sr), ug.fx0), ix1 = std::min(grid.index(s0.x + sr), ug.fx1);
            const int iy0 = std::max(grid.index(s0.y - sr), ug.fy0), iy1 = std::min(grid.index(s0.y + sr), ug.fy1);
            for (int ix = ix0; ix <= ix1 && !stopped; ++ix) {
                const size_t base = size_t(ix - ug.fx0) * size_t(ug.fny);
                for (int iy = iy0; iy <= iy1 && !stopped; ++iy) {
                    const UnitSlice &sl = ug.fine[base + size_t(iy - ug.fy0)];
                    if (sl.begin == sl.end || sl.zmax <= z_lo || sl.zmin >= z_hi) continue;
                    for (int k = sl.begin; k < sl.end; ++k) {
                        const int m = fine_samples[size_t(k)];
                        const SamplePos &s1 = pos[size_t(m)];
                        if (s1.z <= z_lo) break;
                        if (s1.z >= z_hi) continue;
                        if (m != t && extra(m) && s1.z - s0.z > 0.1 && s1.z - s0.z < 0.35 &&
                            closer(s1.x - s0.x, s1.y - s0.y, 0.5 * (s1.half_width + s0.half_width))) {
                            found(m);
                            if (stop_on_first) { stopped = true; break; }
                        }
                    }
                }
            }
        }
    };
    std::vector<int> unit_slot, unit_base;
    std::vector<std::vector<int>> dependents;
    std::vector<char> dependents_known;
    std::vector<std::string> conflicts;
    int conflict_a = -1, conflict_b = -1;
    using Slot = std::pair<int, int>;
    const Slot before_all {-1, -1}, after_all {std::numeric_limits<int>::max(), std::numeric_limits<int>::max()};
    std::vector<Slot> raw_limit, old_limit;
    bool reset_raw = false;
    std::vector<std::vector<int>> raw, old_raw, old_members;
    std::vector<std::vector<std::pair<int, int>>> unit_runs, old_unit_runs;
    std::vector<char> raw_known, pending, old_known, changed, eligible;
    std::vector<int> changed_units;
    std::vector<int> old_unit_of;
    std::vector<std::atomic<char>> entered(all.size());
    std::vector<int> affected_by(all.size(), -1);
    int calls = 0;
    size_t refined_units = 0;
    std::set<std::pair<int, int>> dropped;
    size_t dropped_edges = 0;
    bool rebuild_units = true;
    const bool wide_cap = curved_tops_mode(object.config().nonplanar_mode.value) &&
        object.config().nonplanar_curved_max_angle.value > 12. + EPSILON;
    constexpr size_t MaxWork = 2000000000;
    size_t work = 0;
    bool   out_of_work = false;
    for (int attempt = 0;; ++ attempt) {
        throw_if_canceled();
        if (rebuild_units || verify_dependents) {
            old_members = std::move(members);
            old_unit_runs = std::move(unit_runs);
            old_raw     = std::move(raw);
            old_known   = std::move(raw_known);
            old_limit = std::move(raw_limit);
            if (reset_raw) { std::fill(old_known.begin(), old_known.end(), 0); reset_raw = false; }
            for (size_t o = 0; o < old_known.size(); ++ o)
                if (pending[o])
                    old_known[o] = 0;
            old_unit_of.resize(unit_of.size());
            old_unit_of.swap(unit_of);
            std::vector<int> group_unit(size_t(span_groups), -1);
            std::array<std::pair<long, int>, max_level + 1> chunks;
            int next = 0;
            std::vector<std::array<int, 3>> runs;
            auto add_run = [&runs](int u, int begin, int end) {
                if (!runs.empty() && runs.back()[0] == u && runs.back()[2] == begin)
                    runs.back()[2] = end;
                else
                    runs.push_back({u, begin, end});
            };
            auto whole_unit = [&](size_t span) {
                int &u = group_unit[size_t(span_group[span])];
                if (u < 0) u = next ++;
                return u;
            };
            for (size_t span = 0; span < spans.size(); ++ span) {
                const auto [first, last] = spans[span];
                if (!path_has_edge[size_t(all[first].path)]) {
                    const int u = whole_unit(span);
                    std::fill(unit_of.begin() + first, unit_of.begin() + last, u);
                    add_run(u, int(first), int(last));
                    continue;
                }
                for (size_t i = first; i < last; ++i) {
                    if (edge_level[i] > 0 && (i == first || edge_level[i - 1] == 0))
                        chunks.fill({ 0, -1 });
                    if (i > first && edge_level[i] == 0 && edge_level[i - 1] == 0)
                        unit_of[i] = unit_of[i - 1];
                    else if (edge_level[i] > 0) {
                        const long at = long(all[i].s / chunk_length(edge_level[i]));
                        std::pair<long, int> &chunk = chunks[size_t(edge_level[i])];
                        if (chunk.second < 0 || chunk.first != at) chunk = { at, next ++ };
                        unit_of[i] = chunk.second;
                    } else
                        unit_of[i] = whole_unit(span);
                    add_run(unit_of[i], int(i), int(i) + 1);
                }
            }
            members.assign(size_t(next), {});
            unit_slot.assign(size_t(next), 0);
            const auto old_zmin = std::move(unit_zmin);
            const auto old_zmax = std::move(unit_zmax);
            unit_zmin.assign(size_t(next), std::numeric_limits<double>::max());
            unit_zmax.assign(size_t(next), -std::numeric_limits<double>::max());
            unit_base.assign(size_t(next), 0);
            changed.assign(size_t(next), 1);
            size_t covered = 0;
            for (const auto &r : runs) covered += size_t(r[2] - r[1]);
            if (covered != unit_of.size() || (!runs.empty() && runs.back()[2] != int(unit_of.size()))) {
                runs.clear();
                for (size_t i = 0; i < unit_of.size(); ++i) add_run(unit_of[i], int(i), int(i) + 1);
            }
            std::vector<size_t> counts(size_t(next), 0), first(size_t(next), 0);
            unit_runs.assign(size_t(next), {});
            for (const auto &[u, begin, end] : runs) {
                if (counts[size_t(u)] == 0) first[size_t(u)] = size_t(begin);
                counts[size_t(u)] += size_t(end - begin);
                unit_runs[size_t(u)].emplace_back(begin, end);
            }
            std::vector<int> new_of(old_members.size(), -1);
            for (int u = 0; u < next; ++u) {
                const int o = old_unit_of[first[size_t(u)]];
                if (attempt > 0 && counts[size_t(u)] == old_members[size_t(o)].size() && unit_runs[size_t(u)] == old_unit_runs[size_t(o)]) {
                    members[size_t(u)] = std::move(old_members[size_t(o)]);
                    unit_zmin[size_t(u)] = old_zmin[size_t(o)];
                    unit_zmax[size_t(u)] = old_zmax[size_t(o)];
                    new_of[size_t(o)] = u;
                    changed[size_t(u)] = 0;
                } else
                    members[size_t(u)].reserve(counts[size_t(u)]);
            }
            for (const auto &[u, begin, end] : runs)
                if (changed[size_t(u)])
                    for (int i = begin; i < end; ++i) members[size_t(u)].push_back(i);
            for (size_t u = 0; u < members.size(); ++u) {
                const size_t last = size_t(members[u].back());
                unit_base[u] = base[last];
                unit_slot[u] = earliest[last];
            }
            dependents.assign(size_t(next), {});
            dependents_known.assign(size_t(next), 0);
            collected_for.assign(size_t(next) + fine_groups.size() + cell_groups.size(), -1);
            raw.assign(size_t(next), {});
            raw_known.assign(size_t(next), 0);
            raw_limit.assign(size_t(next), before_all);
            pending.assign(size_t(next), 0);
            std::vector<BoundingBoxf3> old_bounds = std::move(unit_bounds);
            unit_bounds.assign(size_t(next), {});
            for (size_t o = 0; o < new_of.size(); ++ o)
                if (new_of[o] >= 0) unit_bounds[size_t(new_of[o])] = old_bounds[o];
            for (int u = 0; u < next; ++u)
                if (changed[size_t(u)])
                    for (int t : members[size_t(u)]) {
                        unit_zmin[size_t(u)] = std::min(unit_zmin[size_t(u)], all[size_t(t)].z);
                        unit_zmax[size_t(u)] = std::max(unit_zmax[size_t(u)], all[size_t(t)].z);
                    }
            changed_units.clear();
            for (int u = 0; u < next; ++ u)
                if (changed[size_t(u)])
                    changed_units.push_back(u);
            auto group_cells = [&](const Grid &index, CellIndex &at, std::vector<std::vector<CellGroup>> &cells, std::vector<int> &samples) {
                std::vector<int> touched;
                if (samples.empty()) {
                    at.cell_of.resize(all.size());
                    at.begin.assign(cells.size() + 1, 0);
                    at.touched.assign(cells.size(), 0);
                    for (size_t i = 0; i < all.size(); ++ i) {
                        at.cell_of[i] = index.cell_slot(index.index(all[i].x), index.index(all[i].y));
                        ++ at.begin[size_t(at.cell_of[i]) + 1];
                    }
                    for (size_t k = 0; k < cells.size(); ++ k) {
                        if (at.begin[k + 1] > 0) touched.push_back(int(k));
                        at.begin[k + 1] += at.begin[k];
                    }
                    std::vector<int> fill(at.begin.begin(), at.begin.end() - 1);
                    samples.resize(all.size());
                    for (size_t i = 0; i < all.size(); ++ i)
                        samples[size_t(fill[size_t(at.cell_of[i])] ++)] = int(i);
                } else {
                    for (int u : changed_units)
                        for (int m : members[size_t(u)])
                            if (char &seen = at.touched[size_t(at.cell_of[size_t(m)])]; ! seen) {
                                seen = 1;
                                touched.push_back(at.cell_of[size_t(m)]);
                            }
                    for (int cell : touched) at.touched[size_t(cell)] = 0;
                }
                tbb::parallel_for(tbb::blocked_range<size_t>(0, touched.size(), 8), [&](const tbb::blocked_range<size_t> &range) {
                    std::vector<uint64_t> keys;
                    for (size_t i = range.begin(); i < range.end(); ++ i) {
                        const size_t cell = size_t(touched[i]);
                        std::vector<CellGroup> &groups = cells[cell];
                        const int begin = at.begin[cell], end = at.begin[cell + 1];
                        const size_t n = size_t(end - begin);
                        keys.resize(n);
                        uint64_t *kp = keys.data();
                        bool sorted = true;
                        uint64_t prev_key = 0;
                        for (size_t idx = 0; idx < n; ++idx) {
                            const size_t sidx = size_t(samples[size_t(begin) + idx]);
                            const uint64_t key = uint64_t(uint32_t(unit_of[sidx])) << 32 | height_rank[sidx];
                            if (idx > 0 && key < prev_key) sorted = false;
                            prev_key = key;
                            kp[idx] = key;
                        }
                        if (!sorted) {
                            if (n <= 24) {
                                for (size_t a = 1; a < n; ++a) {
                                    const uint64_t v = kp[a];
                                    size_t b = a;
                                    while (b > 0 && kp[b - 1] > v) {
                                        kp[b] = kp[b - 1];
                                        --b;
                                    }
                                    kp[b] = v;
                                }
                            } else {
                                std::sort(kp, kp + n);
                            }
                        }
                        groups.clear();
                        int prev_m = -1;
                        for (size_t idx = 0, unit = size_t(-1); idx < n; ++idx) {
                            const uint64_t key = kp[idx];
                            const int m = by_height[size_t(uint32_t(key))];
                            const int k = begin + int(idx);
                            samples[size_t(k)] = m;
                            const size_t ku = size_t(key >> 32);
                            if (ku == unit) {
                                groups.back().end = k + 1;
                                prev_m = m;
                                continue;
                            }
                            if (!groups.empty())
                                groups.back().zmin = pos[size_t(prev_m)].z;
                            unit = ku;
                            prev_m = m;
                            const double mz = pos[size_t(m)].z;
                            groups.push_back({members[unit].front(), mz, mz, k, k + 1});
                        }
                        if (!groups.empty())
                            groups.back().zmin = pos[size_t(prev_m)].z;
                    }
                });
            };
            group_cells(coarse, coarse_index, cell_groups, cell_samples);
            group_cells(grid, fine_index, fine_groups, fine_samples);
            eligible.assign(size_t(next), 0);
            for (int u = 0; u < next; ++ u) {
                if (changed[size_t(u)])
                    continue;
                const int o = old_unit_of[size_t(members[size_t(u)].front())];
                if (! old_known[size_t(o)])
                    continue;
                std::vector<int> &list = raw[size_t(u)];
                list = std::move(old_raw[size_t(o)]);
                size_t kept = 0;
                for (int v : list)
                    if (new_of[size_t(v)] >= 0) list[kept ++] = new_of[size_t(v)];
                list.resize(kept);
                raw_known[size_t(u)] = 1;
                raw_limit[size_t(u)] = old_limit[size_t(o)];
                pending[size_t(u)] = 1;
            }
        } else {
            for (size_t u = 0; u < members.size(); ++u) {
                unit_slot[u] = earliest[size_t(members[u].back())];
                dependents[u].clear();
            }
            std::fill(dependents_known.begin(), dependents_known.end(), 0);
            std::fill(collected_for.begin(), collected_for.end(), -1);
        }
        rebuild_units = false;
        const std::vector<int> unit_first = unit_slot;
        auto collect_samples = [&](int u, const std::vector<char> *only, double material_top, const int *first, const int *last, std::vector<int> &out, std::vector<int> &marker, int call) {
            const double floor = unit_zmin[size_t(u)] + std::min(block_dz_min, 0.1 - 1e-6);
            const size_t stamp_base = members.size();
            for (const int *t = first; t != last; ++ t) {
                if (verify_dependents) {
                    visit_followers(*t,
                        [&](int m) { const int v = unit_of[size_t(m)]; return v != u && marker[size_t(v)] != u && (only == nullptr || (*only)[size_t(v)]); },
                        [&](int m) { const int v = unit_of[size_t(m)]; if (marker[size_t(v)] != u) { marker[size_t(v)] = u; out.push_back(v); } },
                        false);
                } else {
                    const SamplePos &s0 = pos[size_t(*t)];
                    auto collect = [&](double radius, double z_lo, double z_hi, bool stacked) {
                        if (radius <= 0.) return;
                        grid.visit_cells(s0.x, s0.y, radius, [&](size_t cell) {
                            const size_t stamp = stamp_base + cell;
                            if (marker[stamp] == call) return;
                            const double czmax = fine_zmax[cell];
                            if (czmax <= floor) { marker[stamp] = call; return; }
                            if (czmax <= z_lo) return;
                            bool complete = true;
                            for (const CellGroup &g : fine_groups[cell]) {
                                if (g.zmax <= floor) continue;
                                const int v = unit_of[size_t(g.front)];
                                if (v == u || marker[size_t(v)] == u || (only != nullptr && !(*only)[size_t(v)]))
                                    continue;
                                if (g.zmax <= z_lo || g.zmin >= z_hi) {
                                    complete = false;
                                    continue;
                                }
                                for (int k = g.begin; k < g.end; ++k) {
                                    const int m = fine_samples[size_t(k)];
                                    const SamplePos &s1 = pos[size_t(m)];
                                    if (s1.z <= z_lo) break;
                                    if (s1.z >= z_hi) continue;
                                    const bool follows = stacked
                                        ? s1.z - s0.z > 0.1 && s1.z - s0.z < 0.35 &&
                                          closer(s1.x - s0.x, s1.y - s0.y, 0.5 * (s1.half_width + s0.half_width))
                                        : blocks_pos(s1, s0);
                                    if (follows) {
                                        marker[size_t(v)] = u;
                                        out.push_back(v);
                                        break;
                                    }
                                }
                                complete &= marker[size_t(v)] == u;
                            }
                            if (complete) marker[stamp] = call;
                        });
                    };
                    collect(reach(*t, material_top), s0.z + block_dz_min, std::numeric_limits<double>::max(), false);
                    collect(2. * s0.half_width, s0.z + 0.1 - 1e-6, s0.z + 0.35 + 1e-6, true);
                }
                collect_box_dependents(*t, u, out, only, material_top, marker, call);
            }
        };
        tbb::enumerable_thread_specific<std::pair<std::vector<int>, std::vector<int>>> workers(
            [&]() { return std::make_pair(std::vector<int>(collected_for.size(), -1), std::vector<int>()); });
        auto collect_dependents = [&](int u, bool only_changed, Slot from, Slot to, std::vector<int> &out) {
            work += members.size() + members[size_t(u)].size();
            std::vector<int> picked;
            struct Unpick {
                std::vector<char> &eligible;
                std::vector<int>  &picked;
                ~Unpick() { for (int v : picked) eligible[size_t(v)] = 0; }
            } unpick { eligible, picked };
            double material_top = -std::numeric_limits<double>::max();
            const auto pick = [&](int v) {
                const Slot key {unit_first[size_t(v)], unit_base[size_t(v)]};
                if (v != u && key > from && key <= to) {
                    eligible[size_t(v)] = 1;
                    picked.push_back(v);
                    material_top = std::max(material_top, unit_zmax[size_t(v)]);
                }
            };
            if (only_changed)
                for (int v : changed_units) pick(v);
            else
                for (int v = 0; v < int(members.size()); ++v) pick(v);
            if (material_top == -std::numeric_limits<double>::max()) return;
            for (int v : out) collected_for[size_t(v)] = u;
            const int call = calls++;
            std::vector<int> affected;
            if (only_changed && !verify_dependents) {
                const BoundingBoxf3 &reached = bound_unit(u);
                auto query = [&](const Vec2d &lo, const Vec2d &hi, double top) {
                    if (top < unit_zmin[size_t(u)] || reached.max.x() < lo.x() - 1e-6 || reached.min.x() > hi.x() + 1e-6 ||
                        reached.max.y() < lo.y() - 1e-6 || reached.min.y() > hi.y() + 1e-6)
                        return;
                    auto affects = [&](int t) {
                        const Sample &q = all[size_t(t)];
                        if (affected_by[size_t(t)] != call && q.z < top + 1e-6 && q.x >= lo.x() - 1e-6 && q.x <= hi.x() + 1e-6 &&
                            q.y >= lo.y() - 1e-6 && q.y <= hi.y() + 1e-6) {
                            affected_by[size_t(t)] = call;
                            affected.push_back(t);
                        }
                    };
                    if (members[size_t(u)].size() < 256) {
                        for (int t : members[size_t(u)]) affects(t);
                        return;
                    }
                    grid.visit_cells_in(lo.x() - 1e-6, lo.y() - 1e-6, hi.x() + 1e-6, hi.y() + 1e-6, [&](size_t cell) {
                        const std::vector<CellGroup> &groups = fine_groups[cell];
                        const int front = members[size_t(u)].front();
                        const auto g = std::lower_bound(groups.begin(), groups.end(), front, [](const CellGroup &a, int f) { return a.front < f; });
                        if (g == groups.end() || g->front != front || g->zmin >= top + 1e-6) return;
                        for (int k = g->end; k-- > g->begin && pos[size_t(fine_samples[size_t(k)])].z < top + 1e-6;)
                            affects(fine_samples[size_t(k)]);
                    });
                };
                const double grow = max_half_width + model.bead_margin + model.safety_mm + model.sample_step;
                for (const int picked_unit : picked) {
                    const size_t v = size_t(picked_unit);
                    if (collected_for[v] == u) continue;
                    const BoundingBoxf3 &box = bound_unit(picked_unit);
                    if (reached.min.x() > box.max.x() - far_min.x() || reached.max.x() < box.min.x() - far_max.x() ||
                        reached.min.y() > box.max.y() - far_min.y() || reached.max.y() < box.min.y() - far_max.y() ||
                        unit_zmin[size_t(u)] > box.max.z() - far_bottom)
                        continue;
                    for (const auto &ring : m_model.ring_list) {
                        const Vec2d pad = Vec2d::Constant(ring.radius + grow);
                        query(box.min.head<2>() - pad, box.max.head<2>() + pad, box.max.z() - ring.bottom + model.safety_mm);
                    }
                    for (const auto &body : model.boxes)
                        query(box.min.head<2>() - Vec2d(body.x_max + grow, body.y_max + grow),
                              box.max.head<2>() - Vec2d(body.x_min - grow, body.y_min - grow), box.max.z() - body.bottom + model.safety_mm);
                    const Vec2d pad = Vec2d::Constant(max_half_width);
                    query(box.min.head<2>() - pad, box.max.head<2>() + pad, box.max.z() - 0.1);
                }
                std::sort(affected.begin(), affected.end());
            }
            const std::vector<int> &samples = only_changed && !verify_dependents ? affected : members[size_t(u)];
            if (samples.size() < 256 || verify_dependents) {
                collect_samples(u, &eligible, material_top, samples.data(), samples.data() + samples.size(), out, collected_for, call);
                return;
            }
            for (auto &w : workers)
                w.second.clear();
            tbb::parallel_for(tbb::blocked_range<size_t>(0, samples.size(), 64), [&](const tbb::blocked_range<size_t> &range) {
                auto &[marker, found] = workers.local();
                collect_samples(u, &eligible, material_top, samples.data() + range.begin(), samples.data() + range.end(), found, marker, call);
            });
            for (auto &w : workers)
                for (int v : w.second)
                    if (collected_for[size_t(v)] != u) {
                        collected_for[size_t(v)] = u;
                        out.push_back(v);
                    }
        };
        auto dependents_of = [&](int u) -> const std::vector<int>& {
            const Slot needed = verify_dependents ? after_all : Slot {unit_slot[size_t(u)], unit_base[size_t(u)]};
            if (!dependents_known[size_t(u)] || needed > raw_limit[size_t(u)]) {
                std::vector<int> &list = raw[size_t(u)];
                const bool carried = raw_known[size_t(u)];
                if (!carried) {
                    collect_dependents(u, false, before_all, needed, list);
                    raw_known[size_t(u)] = 1;
                    raw_limit[size_t(u)] = needed;
                } else {
                    if (pending[size_t(u)]) {
                        collect_dependents(u, true, before_all, raw_limit[size_t(u)], list);
                        pending[size_t(u)] = 0;
                    }
                    if (needed > raw_limit[size_t(u)]) {
                        collect_dependents(u, false, raw_limit[size_t(u)], needed, list);
                        raw_limit[size_t(u)] = needed;
                    }
                }
                std::sort(list.begin(), list.end());
                if (carried && verify_dependents) {
                    std::vector<int> saved = collected_for, fresh;
                    std::fill(collected_for.begin(), collected_for.end(), -1);
                    collect_dependents(u, false, before_all, after_all, fresh);
                    std::sort(fresh.begin(), fresh.end());
                    collected_for = std::move(saved);
                    if (fresh != list)
                        throw Slic3r::RuntimeError("Nonplanar deposition order: carried dependents differ from a fresh computation (attempt " +
                                                   std::to_string(attempt + 1) + ", unit " + std::to_string(u) + ")");
                }
                dependents[size_t(u)].clear();
                for (int v : list)
                    if (!dropped.count({members[size_t(u)].front(), members[size_t(v)].front()}))
                        dependents[size_t(u)].push_back(v);
                dependents_known[size_t(u)] = 1;
            }
            return dependents[size_t(u)];
        };
        auto unit_after = [&](int a, int b) {
            return unit_slot[size_t(a)] > unit_slot[size_t(b)] ||
                (unit_slot[size_t(a)] == unit_slot[size_t(b)] && unit_base[size_t(a)] > unit_base[size_t(b)]);
        };
        auto slot_after = [&](int u, int v) {
            const int su = unit_slot[size_t(u)];
            if (su % 2 == 0)
                return su + 1;
            return unit_base[size_t(v)] > unit_base[size_t(u)] ? su : su + 2;
        };

        if (attempt == 0) {
            auto rests_on = [](const SamplePos &upper, const SamplePos &lower) {
                return upper.z - lower.z > 0.1 && upper.z - lower.z < 0.35 &&
                    closer(upper.x - lower.x, upper.y - lower.y, 0.5 * (upper.half_width + lower.half_width));
            };
            const double below_margin = std::min(block_dz_min, 0.1 - 1e-6);
            std::vector<std::atomic<char>> clear(first_conformal);
            for (size_t T = 0; T < members.size() && conflict_a < 0; ++ T) {
                const int t0 = members[T].front();
                if (! i_is_conformal(t0))
                    continue;
                const ExtrusionPath &tp = *sampled[size_t(all[size_t(t0)].path)].path;
                if (! (tp.nonplanar_source && tp.distance_to_top < 0.001f))
                    continue;
                throw_if_canceled();
                const BoundingBoxf3 &t_bounds = bound_unit(int(T));
                const double top_zmax = t_bounds.max.z();
                const double p_zmax = top_zmax - below_margin + 1e-6;
                const UnitGrid t_grid = build_unit_grid(int(T), false);
                for (std::atomic<char> &c : clear)
                    c.store(0, std::memory_order_relaxed);
                auto obstructs = [&](int p) {
                    if (unit_after(unit_of[size_t(p)], int(T)))
                        return false;
                    const SamplePos &sp = pos[size_t(p)];
                    const double rp = reach(p);
                    if (rp > 0. && top_zmax > sp.z + block_dz_min &&
                        sp.x + rp >= t_bounds.min.x() && sp.x - rp <= t_bounds.max.x() &&
                        sp.y + rp >= t_bounds.min.y() && sp.y - rp <= t_bounds.max.y()) {
                        const double zlo = sp.z + block_dz_min;
                        if (t_grid.small) {
                            for (int m : members[T])
                                if (m != p && pos[size_t(m)].z > zlo && blocks_pos(pos[size_t(m)], sp, true))
                                    return true;
                        } else if (!t_grid.fine.empty()) {
                            const int ix0 = std::max(grid.index(sp.x - rp), t_grid.fx0), ix1 = std::min(grid.index(sp.x + rp), t_grid.fx1);
                            const int iy0 = std::max(grid.index(sp.y - rp), t_grid.fy0), iy1 = std::min(grid.index(sp.y + rp), t_grid.fy1);
                            for (int ix = ix0; ix <= ix1; ++ix) {
                                const size_t base = size_t(ix - t_grid.fx0) * size_t(t_grid.fny);
                                for (int iy = iy0; iy <= iy1; ++iy) {
                                    const UnitSlice &sl = t_grid.fine[base + size_t(iy - t_grid.fy0)];
                                    if (sl.begin == sl.end || sl.zmax <= zlo) continue;
                                    for (int k = sl.begin; k < sl.end; ++k) {
                                        const int m = fine_samples[size_t(k)];
                                        if (pos[size_t(m)].z <= zlo) break;
                                        if (m != p && blocks_pos(pos[size_t(m)], sp, true))
                                            return true;
                                    }
                                }
                            }
                        }
                    }
                    const double sr = 2. * sp.half_width;
                    const double zlo = sp.z + 0.1 - 1e-6, zhi = sp.z + 0.35 + 1e-6;
                    if (top_zmax > zlo && t_bounds.min.z() < zhi &&
                        sp.x + sr >= t_bounds.min.x() && sp.x - sr <= t_bounds.max.x() &&
                        sp.y + sr >= t_bounds.min.y() && sp.y - sr <= t_bounds.max.y()) {
                        if (t_grid.small) {
                            for (int m : members[T])
                                if (m != p && pos[size_t(m)].z > zlo && pos[size_t(m)].z < zhi && rests_on(pos[size_t(m)], sp))
                                    return true;
                        } else if (!t_grid.fine.empty()) {
                            const int ix0 = std::max(grid.index(sp.x - sr), t_grid.fx0), ix1 = std::min(grid.index(sp.x + sr), t_grid.fx1);
                            const int iy0 = std::max(grid.index(sp.y - sr), t_grid.fy0), iy1 = std::min(grid.index(sp.y + sr), t_grid.fy1);
                            for (int ix = ix0; ix <= ix1; ++ix) {
                                const size_t base = size_t(ix - t_grid.fx0) * size_t(t_grid.fny);
                                for (int iy = iy0; iy <= iy1; ++iy) {
                                    const UnitSlice &sl = t_grid.fine[base + size_t(iy - t_grid.fy0)];
                                    if (sl.begin == sl.end || sl.zmax <= zlo || sl.zmin >= zhi) continue;
                                    for (int k = sl.begin; k < sl.end; ++k) {
                                        const int m = fine_samples[size_t(k)];
                                        const SamplePos &sm = pos[size_t(m)];
                                        if (sm.z <= zlo) break;
                                        if (sm.z >= zhi) continue;
                                        if (m != p && rests_on(sm, sp))
                                            return true;
                                    }
                                }
                            }
                        }
                    }
                    return false;
                };
                auto first_obstacle = [&](int t) {
                    const SamplePos &st = pos[size_t(t)];
                    int hit = -1;
                    auto candidate = [&](int p) {
                        if (obstructs(p)) {
                            hit = p;
                            return true;
                        }
                        clear[size_t(p)].store(1, std::memory_order_relaxed);
                        return false;
                    };
                    auto open = [&](int p) { return ! i_is_conformal(p) && ! clear[size_t(p)].load(std::memory_order_relaxed); };
                    const double r = reach(t);
                    if (r > 0)
                        grid.visit_z_until(st.x, st.y, r, st.z + block_dz_min, p_zmax, z_of, [&](int p) {
                            return open(p) && blocks_pos(pos[size_t(p)], st, true) && candidate(p);
                        });
                    if (hit < 0)
                        grid.visit_z_until(st.x, st.y, 2. * st.half_width, st.z + 0.1 - 1e-6, std::min(st.z + 0.35 + 1e-6, p_zmax), z_of, [&](int p) {
                            return open(p) && rests_on(pos[size_t(p)], st) && candidate(p);
                        });
                    return hit;
                };
                const std::vector<int> &tops = members[T];
                std::atomic<size_t> struck { tops.size() };
                tbb::parallel_for(tbb::blocked_range<size_t>(0, tops.size(), 64), [&](const tbb::blocked_range<size_t> &range) {
                    for (size_t i = range.begin(); i < range.end() && i < struck.load(std::memory_order_relaxed); ++i)
                        if (first_obstacle(tops[i]) >= 0) {
                            size_t seen = struck.load();
                            while (i < seen && ! struck.compare_exchange_weak(seen, i)) {}
                            break;
                        }
                });
                if (struck < tops.size()) {
                    conflict_a = tops[struck];
                    conflict_b = first_obstacle(conflict_a);
                }
            }
            if (conflict_a >= 0) {
                conflicts.emplace_back(describe(all[size_t(conflict_b)], "planar material") + " and " +
                    describe(all[size_t(conflict_a)], "top shell") + " strictly obstruct each other (early check)");
                break;
            }
        }

        std::vector<int> parent(members.size(), -1);
        std::vector<int> worklist;
        std::vector<int> cycle;
        for (size_t u = 0; u < members.size(); ++ u)
            if (i_is_conformal(members[u].front()))
                worklist.push_back(int(u));
        size_t visited = 0;
        while (! worklist.empty() && cycle.empty()) {
            if ((++ visited & 255) == 0)
                throw_if_canceled();
            const int u = worklist.back();
            worklist.pop_back();
            for (int v : dependents_of(u)) {
                if (unit_after(v, u))
                    continue;
                for (int w = u, steps = 0; w != -1 && steps < 100000; w = parent[size_t(w)], ++ steps)
                    if (w == v) {
                        for (int c = u; c != v; c = parent[size_t(c)])
                            cycle.push_back(c);
                        cycle.push_back(v);
                        break;
                    }
                if (! cycle.empty())
                    break;
                unit_slot[size_t(v)] = slot_after(u, v);
                parent[size_t(v)] = u;
                worklist.push_back(v);
            }
        }
        work += visited;
        if (cycle.empty())
            break;
        if (! banded) {
            bool lower_shell = false;
            for (int c : cycle) {
                const ExtrusionPath &path = *sampled[size_t(all[size_t(members[size_t(c)].front())].path)].path;
                lower_shell |= path.nonplanar_source && path.distance_to_top > 0.001f;
            }
            if (lower_shell) {
                banded = true;
                reset_raw = true;
                rebuild_units = true;
                compute_earliest();
                make_spans();
                std::fill(path_has_edge.begin(), path_has_edge.end(), 0);
                std::fill(edge_level.begin(), edge_level.end(), 0);
                dropped.clear();
                refined_units = 0;
                dropped_edges = 0;
                BOOST_LOG_TRIVIAL(info) << "Nonplanar deposition order: a lower shell is in a cycle; planning the lower shells in height bands";
                continue;
            }
        }
        bool progress = false;
        out_of_work = work > MaxWork;
        const bool exhausted = out_of_work;
        for (size_t k = 0; k < cycle.size() && ! exhausted; ++ k) {
            throw_if_canceled();
            const int c = cycle[k];
            const int i0 = members[size_t(c)].front();
            const Sampled &src = sampled[size_t(all[size_t(i0)].path)];
            if (src.path->nonplanar_source && src.path->distance_to_top < 0.001f)
                continue;
            if (members[size_t(c)].size() <= 1)
                continue;
            bool all_edge = true;
            for (int t : members[size_t(c)])
                all_edge &= edge_level[size_t(t)] > 0;
            if (all_edge) {
                if (edge_level[size_t(i0)] < max_level) {
                    for (int t : members[size_t(c)])
                        ++ edge_level[size_t(t)];
                    progress = true;
                    ++ refined_units;
                    rebuild_units = true;
                }
                continue;
            }
            const int leader   = cycle[(k + 1) % cycle.size()];
            const int follower = cycle[(k + cycle.size() - 1) % cycle.size()];
            bound_unit(c);
            bound_unit(follower);
            const UnitGrid c_grid = build_unit_grid(c, true);
            const UnitGrid f_grid = build_unit_grid(follower, true);
            const std::vector<int> &leads = members[size_t(leader)], &own = members[size_t(c)];
            tbb::parallel_for(tbb::blocked_range<size_t>(0, leads.size(), 64), [&](const tbb::blocked_range<size_t> &range) {
                for (size_t i = range.begin(); i < range.end(); ++i)
                    visit_unit_followers(leads[i], c, c_grid, [&](int m) { return !entered[size_t(m)].load(std::memory_order_relaxed); },
                                         [&](int m) { entered[size_t(m)].store(1, std::memory_order_relaxed); }, false);
            });
            std::vector<char> leaves(own.size(), 0);
            tbb::parallel_for(tbb::blocked_range<size_t>(0, own.size(), 64), [&](const tbb::blocked_range<size_t> &range) {
                for (size_t i = range.begin(); i < range.end(); ++i)
                    visit_unit_followers(own[i], follower, f_grid, [&](int) { return !leaves[i]; }, [&](int) { leaves[i] = 1; }, true);
            });
            std::vector<int> entering, leaving;
            for (size_t i = 0; i < own.size(); ++i) {
                if (entered[size_t(own[i])].exchange(0, std::memory_order_relaxed)) entering.push_back(own[i]);
                if (leaves[i]) leaving.push_back(own[i]);
            }
            std::vector<std::pair<int, double>> involved;
            for (int m : entering.empty() || (! leaving.empty() && leaving.size() < entering.size()) ? leaving : entering)
                involved.emplace_back(all[size_t(m)].path, all[size_t(m)].s);
            std::sort(involved.begin(), involved.end());
            bool marked = false;
            for (int t : own) {
                if (edge_level[size_t(t)] > 0)
                    continue;
                const Sample &st = all[size_t(t)];
                auto is_near = [&](const std::pair<int, double> &m) { return m.first == st.path && std::abs(m.second - st.s) < scaled<double>(edge_band); };
                const auto it = std::lower_bound(involved.begin(), involved.end(), std::make_pair(st.path, st.s));
                if ((it != involved.end() && is_near(*it)) || (it != involved.begin() && is_near(*std::prev(it)))) {
                    edge_level[size_t(t)] = 1;
                    path_has_edge[size_t(st.path)] = 1;
                    marked = true;
                }
            }
            if (marked) {
                progress = true;
                ++ refined_units;
                rebuild_units = true;
            }
        }
        if (! progress && ! exhausted) {
            auto holds_strictly_needed = [&](int u, int v) {
                for (int t : members[size_t(u)])
                    for (int m : members[size_t(v)]) {
                        const Sample &st = all[size_t(t)], &sm = all[size_t(m)];
                        if (blocks(sm, st, true))
                            return true;
                        if (sm.z - st.z > 0.1 && sm.z - st.z < 0.35 &&
                            std::hypot(sm.x - st.x, sm.y - st.y) < 0.5 * (sm.half_width + st.half_width))
                            return true;
                    }
                return false;
            };
            const size_t n = cycle.size();
            for (size_t k = 0; k < n; ++ k) {
                const int follower = cycle[k], leader = cycle[(k + 1) % n];
                if (! holds_strictly_needed(leader, follower) &&
                    dropped.insert({ members[size_t(leader)].front(), members[size_t(follower)].front() }).second) {
                    progress = true;
                    ++ dropped_edges;
                }
            }
        }
        if (! progress) {
            const size_t n = cycle.size();
            for (size_t k = 0; k < n && conflicts.size() < 8; ++ k) {
                const int follower = cycle[k], leader = cycle[(k + 1) % n];
                for (int t : members[size_t(leader)]) {
                    bool found = false;
                    for (int m : members[size_t(follower)]) {
                        const Sample &st = all[size_t(t)], &sm = all[size_t(m)];
                        const bool access = blocks(sm, st, true);
                        const bool rests  = sm.z - st.z > 0.1 && sm.z - st.z < 0.35 &&
                            std::hypot(sm.x - st.x, sm.y - st.y) < 0.5 * (sm.half_width + st.half_width);
                        if (access || rests) {
                            if (conflict_a < 0) {
                                conflict_a = t;
                                conflict_b = m;
                            }
                            conflicts.emplace_back(describe(sm, i_is_conformal(m) ? "conformal shell" : "planar material") +
                                (access ? " obstructs the tool at " : " rests on ") +
                                describe(st, i_is_conformal(t) ? "conformal shell" : "planar material"));
                            found = true;
                            break;
                        }
                    }
                    if (found)
                        break;
                }
            }
        }
        if (! progress) {
            if (conflict_a < 0 && cycle.size() >= 2) {
                conflict_a = members[size_t(cycle[0])].front();
                conflict_b = members[size_t(cycle[1])].front();
            }
            if (conflicts.empty())
            for (int c : cycle)
                if (conflicts.size() < 8)
                    conflicts.emplace_back(describe(all[size_t(members[size_t(c)].front())],
                        i_is_conformal(members[size_t(c)].front()) ? "conformal shell" : "planar material"));
            break;
        }
        BOOST_LOG_TRIVIAL(info) << "Nonplanar deposition order: cycle of " << cycle.size()
            << " units resolved by refining wall loops or dropping marginal access edges (attempt " << attempt + 1 << ")";
    }
    for (size_t i = 0; i < all.size(); ++ i)
        all[i].slot = unit_slot[size_t(unit_of[i])];

    if (const char *debug = research_switch("NONPLANAR_PLAN_DEBUG")) {
        double dx = 0, dy = 0, dr = 0;
        if (std::sscanf(debug, "%lf,%lf,%lf", &dx, &dy, &dr) == 3) {
            for (size_t i = 0; i < all.size(); ++ i)
                if (std::hypot(all[i].x - dx, all[i].y - dy) <= dr)
                    BOOST_LOG_TRIVIAL(error) << "plan sample " << i << (i >= first_conformal ? " conformal" : " planar")
                        << " x=" << all[i].x << " y=" << all[i].y << " z=" << all[i].z << " layer=" << all[i].layer
                        << " base=" << base[i] << " slot=" << all[i].slot << " unit=" << unit_of[i] << " edge=" << edge_level[i]
                        << " path=" << all[i].path_id;
        }
    }

    if (! conflicts.empty()) {
        std::string details = "Nonplanar deposition order: these units must each precede and follow one another: ";
        for (size_t i = 0; i < conflicts.size(); ++ i)
            details += (i ? "; " : "") + conflicts[i];
        BOOST_LOG_TRIVIAL(error) << details;
        auto kind = [&](int i) -> std::string {
            const ExtrusionPath &path = *sampled[size_t(all[size_t(i)].path)].path;
            if (path.nonplanar_source)
                return path.distance_to_top < 0.001f ? "nonplanar top surface" : "nonplanar shell below the top surface";
            return is_perimeter(path.role()) ? "walls" : "infill";
        };
        const double angle = object.config().nonplanar_curved_max_angle.value;
        std::string message = "Nonplanar slicing failed";
        if (conflict_a >= 0) {
            const Sample &a = all[size_t(conflict_a)];
            const std::string ka = kind(conflict_a), kb = kind(conflict_b);
            message += nonplanar_location(a.z, size_t(std::max(0, a.layer))) + ": no print order avoids a hotend collision there. " +
                (ka == kb ? "Oops, print order conflict in " + ka + ": " + ka + " and " + kb : ka + " and " + kb) +
                " all need to go first so the print head can clear!";
        } else
            message += ": no print order avoids a hotend collision.";
        char hint[160];
        std::snprintf(hint, sizeof(hint), " Lower \"Maximum nonplanar angle\" to %g° or less and slice again.", nonplanar_suggested_angle(angle));
        message += hint;
        std::vector<int> surfaces;
        for (int sample : {conflict_a, conflict_b})
            if (sample >= 0) {
                const ExtrusionPath &path = *sampled[size_t(all[size_t(sample)].path)].path;
                if (path.nonplanar_source && path.source_surface_id >= 0 &&
                    std::find(surfaces.begin(), surfaces.end(), path.source_surface_id) == surfaces.end())
                    surfaces.push_back(path.source_surface_id);
            }
        if (out_of_work && ! wide_cap) {
            BOOST_LOG_TRIVIAL(warning) << object.model_object()->name << ": the deposition order search ran past its work budget; its curved tops print planar";
            for (const Sampled &s : sampled)
                if (s.path->nonplanar_source && s.path->source_surface_id >= 0 &&
                    std::find(surfaces.begin(), surfaces.end(), s.path->source_surface_id) == surfaces.end())
                    surfaces.push_back(s.path->source_surface_id);
        }
        if (!surfaces.empty() || wide_cap)
            throw CurvedTopsAccessError(message, object.id().id, std::move(surfaces));
        throw Slic3r::SlicingError(message, object.id().id);
    }

    for (size_t i = 0; i < all.size();) {
        size_t j = i;
        while (j < all.size() && all[j].path == all[i].path)
            ++ j;
        const int regular = 2 * all[i].layer;
        bool moved = false;
        for (size_t k = i; k < j; ++ k)
            moved |= all[k].slot != regular;
        if (moved) {
            bool earlier = false;
            for (size_t k = i; k < j; ++ k)
                earlier |= all[k].slot < regular;
            ++ (earlier ? result.advanced_paths : result.deferred_paths);
            result.deferred_samples += j - i;
            const Points pts = sampled[size_t(all[i].path)].path->polyline.to_polyline().points;
            NonplanarDeferral::PathPlan plan { pts.front(), pts[1], pts[pts.size() - 2], pts.back(), all[j - 1].s, {} };
            plan.breaks.emplace_back(0., all[i].slot);
            for (size_t k = i + 1; k < j; ++ k)
                if (all[k].slot != all[k - 1].slot)
                    plan.breaks.emplace_back(0.5 * (all[k - 1].s + all[k].s), all[k].slot);
            if (plan.breaks.size() > 1)
                ++ result.cut_paths;
            result.layers[size_t(all[i].layer)][all[i].path_id].push_back(std::move(plan));
        }
        i = j;
    }
    result.refined_units = refined_units;
    BOOST_LOG_TRIVIAL(info) << "Nonplanar deposition order: " << result.conformal_samples << " conformal and "
        << result.planar_samples << " planar samples; " << result.deferred_paths << " paths ("
        << result.deferred_samples << " samples) moved, " << result.cut_paths << " planar paths cut in "
        << result.refined_units << " refined wall units, " << dropped_edges << " marginal access edges dropped"
        << (banded ? ", lower shells in height bands" : ", all shells whole");
    return result;
}

void NonplanarHeightMap::clear()
{
    m_fine.h.clear();
    m_mid.h.clear();
    m_coarse.h.clear();
    m_max_z = -1e9;
}

void NonplanarHeightMap::allocate()
{
    for (auto [grid, cell] : { std::make_pair(&m_fine, 0.1), std::make_pair(&m_mid, 0.5), std::make_pair(&m_coarse, 2.) }) {
        grid->cell = cell;
        grid->n    = int(std::lround(extent / cell));
        grid->h.assign(size_t(grid->n) * size_t(grid->n), -1e9f);
    }
}

bool NonplanarHeightMap::Grid::index(double x, double y, int &ix, int &iy) const
{
    ix = int(std::floor((x - origin) / cell));
    iy = int(std::floor((y - origin) / cell));
    return ix >= 0 && iy >= 0 && ix < n && iy < n;
}

static double distance_to_segment(const Vec2d &p, const Vec2d &a, const Vec2d &b)
{
    const Vec2d  d  = b - a;
    const double l2 = d.squaredNorm();
    const double t  = l2 > 0. ? std::clamp((p - a).dot(d) / l2, 0., 1.) : 0.;
    return (a + t * d - p).norm();
}

static bool past_segment(const Vec2d &p, const Vec2d &a, const Vec2d &b, double reach)
{
    const Vec2d  d = b - a, from = p - a;
    const double l2 = d.squaredNorm(), along = from.dot(d), limit = reach * reach;
    if (l2 > 0.) {
        const double cross = from.x() * d.y() - from.y() * d.x();
        const double d2 = along <= 0. ? from.squaredNorm() : along >= l2 ? (p - b).squaredNorm() : cross * cross / l2;
        if (d2 < limit * (1. - 1e-9)) return false;
        if (d2 > limit * (1. + 1e-9)) return true;
    }
    return distance_to_segment(p, a, b) > reach;
}

template<typename Fn>
static void for_segment_pieces(const Vec2d &a, const Vec2d &b, double step, Fn &&fn)
{
    const Vec2d d = b - a;
    const int n = std::max(1, int(std::ceil(d.norm() / step)));
    if (n == 1) {
        fn(a, b);
        return;
    }
    const double inv_n = 1. / double(n);
    Vec2d pa = a;
    for (int k = 1; k <= n; ++k) {
        const Vec2d pb = a + d * (double(k) * inv_n);
        fn(pa, pb);
        pa = pb;
    }
}

template<typename Fn>
static void for_path_pieces(const std::vector<Vec2d> &path, double step, Fn &&fn)
{
    if (path.size() == 1) {
        fn(path.front(), path.front());
        return;
    }
    for (size_t i = 1; i < path.size(); ++i)
        for_segment_pieces(path[i - 1], path[i], step, fn);
}

void NonplanarHeightMap::deposit(const Vec2d &a, const Vec2d &b, double z, double half_width)
{
    if (m_fine.h.empty())
        this->allocate();
    m_max_z = std::max(m_max_z, z);
    const float zf = float(z);
    const double cell = m_fine.cell;
    const double reach = half_width + cell * std::sqrt(0.5);
    const double limit = reach * reach;
    const double lim_lo = limit * (1. - 1e-9), lim_hi = limit * (1. + 1e-9);
    const int fn = m_fine.n, mn = m_mid.n, cn = m_coarse.n;
    for_segment_pieces(a, b, 1., [&](const Vec2d &pa, const Vec2d &pb) {
        int ix0, iy0, ix1, iy1;
        m_fine.index(std::min(pa.x(), pb.x()) - reach, std::min(pa.y(), pb.y()) - reach, ix0, iy0);
        m_fine.index(std::max(pa.x(), pb.x()) + reach, std::max(pa.y(), pb.y()) + reach, ix1, iy1);
        ix0 = std::max(ix0, 0); iy0 = std::max(iy0, 0);
        ix1 = std::min(ix1, fn - 1); iy1 = std::min(iy1, fn - 1);
        const Vec2d d = pb - pa;
        const double l2 = d.squaredNorm();
        for (int iy = iy0; iy <= iy1; ++ iy) {
            float *fine_row = m_fine.h.data() + size_t(iy) * size_t(fn);
            float *mid_row  = m_mid.h.data() + size_t(iy / 5) * size_t(mn);
            float *crs_row  = m_coarse.h.data() + size_t(iy / 20) * size_t(cn);
            const double cy = origin + (iy + 0.5) * cell;
            const double from_y = cy - pa.y();
            for (int ix = ix0; ix <= ix1; ++ ix) {
                if (fine_row[ix] >= zf)
                    continue;
                const double cx = origin + (ix + 0.5) * cell;
                const double from_x = cx - pa.x();
                bool past;
                if (l2 > 0.) {
                    const double along = from_x * d.x() + from_y * d.y();
                    const double d2 = along <= 0. ? (from_x * from_x + from_y * from_y)
                                    : along >= l2 ? ((cx - pb.x()) * (cx - pb.x()) + (cy - pb.y()) * (cy - pb.y()))
                                                  : sqr(from_x * d.y() - from_y * d.x()) / l2;
                    if (d2 < lim_lo) past = false;
                    else if (d2 > lim_hi) past = true;
                    else past = distance_to_segment(Vec2d(cx, cy), pa, pb) > reach;
                } else {
                    past = distance_to_segment(Vec2d(cx, cy), pa, pb) > reach;
                }
                if (past) continue;
                fine_row[ix] = zf;
                float &mid = mid_row[ix / 5];
                if (zf > mid) mid = zf;
                float &coarse = crs_row[ix / 20];
                if (zf > coarse) coarse = zf;
            }
        }
    });
}

double NonplanarHeightMap::max_in_rect(const Grid &grid, double x0, double y0, double x1, double y1) const
{
    int ix0, iy0, ix1, iy1;
    grid.index(x0, y0, ix0, iy0);
    grid.index(x1, y1, ix1, iy1);
    ix0 = std::max(ix0, 0); iy0 = std::max(iy0, 0);
    ix1 = std::min(ix1, grid.n - 1); iy1 = std::min(iy1, grid.n - 1);
    float out = -1e9f;
    const int gn = grid.n;
    const float *data = grid.h.data();
    for (int iy = iy0; iy <= iy1; ++ iy) {
        const float *row = data + size_t(iy) * size_t(gn);
        for (int ix = ix0; ix <= ix1; ++ ix)
            if (row[ix] > out) out = row[ix];
    }
    return double(out);
}

double NonplanarHeightMap::travel_height(const std::vector<Vec2d> &path, const NonplanarClearanceModel &model, double min_z) const
{
    double       z      = min_z;
    const double safety = model.safety_mm;
    if (m_fine.h.empty() || m_max_z + safety <= z)
        return z;
    std::array<NonplanarClearanceModel::Ring, 32> ring_buf;
    std::vector<NonplanarClearanceModel::Ring> ring_vec;
    size_t n_rings = 0;
    NonplanarClearanceModel::Ring *rings = nullptr;
    if (model.nozzle.size() <= ring_buf.size()) {
        n_rings = model.nozzle.size();
        for (size_t i = 0; i < n_rings; ++i) ring_buf[i] = model.nozzle[i];
        rings = ring_buf.data();
    } else {
        ring_vec = model.rings();
        n_rings = ring_vec.size();
        rings = ring_vec.data();
    }
    if (n_rings == 0) {
        ring_buf[0] = { model.contact_allowance_mm, model.tip_radius_mm };
        rings = ring_buf.data();
        n_rings = 1;
    }
    rings[0].bottom = 0.;
    const double cell = m_fine.cell;
    const double half_diagonal = cell * std::sqrt(0.5);
    const double reach         = rings[n_rings - 1].radius + half_diagonal;
    const double reach2        = reach * reach;
    const double reach2_hi     = reach2 * (1. + 1e-9);
    const int fn = m_fine.n, mn = m_mid.n, cn = m_coarse.n;
    for_path_pieces(path, 2., [&](const Vec2d &a, const Vec2d &b) {
        int ix0, iy0, ix1, iy1;
        m_fine.index(std::min(a.x(), b.x()) - reach, std::min(a.y(), b.y()) - reach, ix0, iy0);
        m_fine.index(std::max(a.x(), b.x()) + reach, std::max(a.y(), b.y()) + reach, ix1, iy1);
        ix0 = std::max(ix0, 0); iy0 = std::max(iy0, 0);
        ix1 = std::min(ix1, fn - 1); iy1 = std::min(iy1, fn - 1);
        const Vec2d d = b - a;
        const double l2 = d.squaredNorm();
        for (int iy = iy0; iy <= iy1; ++ iy) {
            const float *fine_row = m_fine.h.data() + size_t(iy) * size_t(fn);
            const float *mid_row  = m_mid.h.data() + size_t(iy / 5) * size_t(mn);
            const float *crs_row  = m_coarse.h.data() + size_t(iy / 20) * size_t(cn);
            const double cy = origin + (iy + 0.5) * cell;
            const double from_y = cy - a.y();
            for (int ix = ix0; ix <= ix1; ++ ix) {
                const int cx = ix / 20;
                if (double(crs_row[cx]) + safety <= z) {
                    ix = (cx + 1) * 20 - 1;
                    continue;
                }
                const int mx = ix / 5;
                if (double(mid_row[mx]) + safety <= z) {
                    ix = (mx + 1) * 5 - 1;
                    continue;
                }
                const double h = double(fine_row[ix]);
                if (h + safety <= z)
                    continue;
                const double cx_mm = origin + (ix + 0.5) * cell;
                const double from_x = cx_mm - a.x();
                if (l2 > 0.) {
                    const double along = from_x * d.x() + from_y * d.y();
                    const double d2 = along <= 0. ? (from_x * from_x + from_y * from_y)
                                    : along >= l2 ? ((cx_mm - b.x()) * (cx_mm - b.x()) + (cy - b.y()) * (cy - b.y()))
                                                  : sqr(from_x * d.y() - from_y * d.x()) / l2;
                    if (d2 > reach2_hi) continue;
                } else if (from_x * from_x + from_y * from_y > reach2_hi) {
                    continue;
                }
                const double dist = distance_to_segment(Vec2d(cx_mm, cy), a, b);
                for (size_t ri = 0; ri < n_rings; ++ri)
                    if (dist <= rings[ri].radius + half_diagonal) {
                        z = std::max(z, h - rings[ri].bottom + safety);
                        break;
                    }
            }
        }
    });
    for (const NonplanarClearanceModel::Box &box : model.boxes) {
        if (m_max_z - box.bottom + safety <= z)
            continue;
        const bool  large = box.x_max - box.x_min > 20.;
        const Grid &grid  = large ? m_coarse : m_mid;
        for_path_pieces(path, large ? 4. : 1., [&](const Vec2d &a, const Vec2d &b) {
            const double h = this->max_in_rect(grid,
                std::min(a.x(), b.x()) + box.x_min, std::min(a.y(), b.y()) + box.y_min,
                std::max(a.x(), b.x()) + box.x_max, std::max(a.y(), b.y()) + box.y_max);
            z = std::max(z, h - box.bottom + safety);
        });
    }
    return z;
}

bool NonplanarHeightMap::supports_travel(const Vec3d &from, const Vec3d &to, double max_gap) const
{
    if (m_fine.h.empty())
        return false;
    const int steps = std::max(1, int(std::ceil((to - from).head<2>().norm() / m_fine.cell)));
    for (int k = 0; k <= steps; ++k) {
        const Vec3d p = from + (to - from) * (double(k) / steps);
        int ix, iy;
        if (!m_fine.index(p.x(), p.y(), ix, iy) || m_fine.at(ix, iy) < p.z() - max_gap)
            return false;
    }
    return true;
}

double NonplanarHeightMap::travel_lift(const Vec3d &from, const Vec3d &to, const NonplanarClearanceModel &model) const
{
    const double min_z = std::min(from.z(), to.z());
    if (m_fine.h.empty() || m_max_z + model.safety_mm <= min_z)
        return 0.;
    const Vec2d a = from.head<2>(), b = to.head<2>(), d = b - a;
    const double length2 = d.squaredNorm(), dz = to.z() - from.z();
    if (length2 < EPSILON * EPSILON)
        return this->travel_height({a}, model, min_z) - min_z;
    double lift = 0.;
    const double inv_length2 = 1. / length2;
    auto height = [&](double lo, double hi) { return from.z() + dz * (dz < 0. ? hi : lo); };
    auto require = [&](double material, double bottom, double tool_z) {
        lift = std::max(lift, material - bottom + model.safety_mm - tool_z);
    };
    const double cell = m_fine.cell;
    const double half_diagonal = cell * std::sqrt(0.5);
    const double reach = model.nozzle.back().radius + half_diagonal;
    const double safety = model.safety_mm;
    const int fn = m_fine.n, mn = m_mid.n, cn = m_coarse.n;
    for_segment_pieces(a, b, 2., [&](const Vec2d &pa, const Vec2d &pb) {
        int ix0, iy0, ix1, iy1;
        m_fine.index(std::min(pa.x(), pb.x()) - reach, std::min(pa.y(), pb.y()) - reach, ix0, iy0);
        m_fine.index(std::max(pa.x(), pb.x()) + reach, std::max(pa.y(), pb.y()) + reach, ix1, iy1);
        ix0 = std::max(ix0, 0); iy0 = std::max(iy0, 0);
        ix1 = std::min(ix1, fn - 1); iy1 = std::min(iy1, fn - 1);
        for (int iy = iy0; iy <= iy1; ++iy) {
            const float *fine_row = m_fine.h.data() + size_t(iy) * size_t(fn);
            const float *mid_row  = m_mid.h.data() + size_t(iy / 5) * size_t(mn);
            const float *crs_row  = m_coarse.h.data() + size_t(iy / 20) * size_t(cn);
            const double cy = origin + (iy + 0.5) * cell;
            for (int ix = ix0; ix <= ix1; ++ix) {
                const double thresh = min_z + lift;
                const int cx = ix / 20;
                if (double(crs_row[cx]) + safety <= thresh) {
                    ix = (cx + 1) * 20 - 1;
                    continue;
                }
                const int mx = ix / 5;
                if (double(mid_row[mx]) + safety <= thresh) {
                    ix = (mx + 1) * 5 - 1;
                    continue;
                }
                const double h = double(fine_row[ix]);
                if (h + safety <= thresh)
                    continue;
                const Vec2d delta(origin + (ix + 0.5) * cell - a.x(), cy - a.y());
                const double dot_d = delta.dot(d);
                const double centre = dot_d * inv_length2;
                const double perpendicular2 = std::max(0., delta.squaredNorm() - sqr(dot_d) * inv_length2);
                if (perpendicular2 > reach * reach)
                    continue;
                for (size_t i = 0; i < model.nozzle.size(); ++i) {
                    const auto &ring = model.nozzle[i];
                    const double radius = ring.radius + half_diagonal;
                    if (perpendicular2 > radius * radius)
                        continue;
                    const double span = std::sqrt((radius * radius - perpendicular2) * inv_length2);
                    const double lo = std::max(0., centre - span), hi = std::min(1., centre + span);
                    if (lo <= hi)
                        require(h, i == 0 ? 0. : ring.bottom, height(lo, hi));
                }
            }
        }
    });
    for (const auto &box : model.boxes) {
        if (m_max_z - box.bottom + safety <= min_z + lift)
            continue;
        const bool large = box.x_max - box.x_min > 20.;
        const Grid &grid = large ? m_coarse : m_mid;
        const int gn = grid.n;
        const double gcell = grid.cell;
        const float *gdata = grid.h.data();
        const double inv_dx = std::abs(d.x()) >= EPSILON ? 1. / d.x() : 0.;
        const double inv_dy = std::abs(d.y()) >= EPSILON ? 1. / d.y() : 0.;
        for_segment_pieces(a, b, large ? 4. : 1., [&](const Vec2d &pa, const Vec2d &pb) {
            int ix0, iy0, ix1, iy1;
            grid.index(std::min(pa.x(), pb.x()) + box.x_min, std::min(pa.y(), pb.y()) + box.y_min, ix0, iy0);
            grid.index(std::max(pa.x(), pb.x()) + box.x_max, std::max(pa.y(), pb.y()) + box.y_max, ix1, iy1);
            ix0 = std::max(ix0, 0); iy0 = std::max(iy0, 0);
            ix1 = std::min(ix1, gn - 1); iy1 = std::min(iy1, gn - 1);
            for (int iy = iy0; iy <= iy1; ++iy) {
                const float *grow = gdata + size_t(iy) * size_t(gn);
                const double cell_y = origin + iy * gcell;
                const double lower_y = cell_y - box.y_max, upper_y = cell_y + gcell - box.y_min;
                double lo_y = 0., hi_y = 1.;
                if (inv_dy == 0.) {
                    if (a.y() < lower_y || a.y() > upper_y) continue;
                } else {
                    const double t0 = (lower_y - a.y()) * inv_dy, t1 = (upper_y - a.y()) * inv_dy;
                    lo_y = std::max(0., std::min(t0, t1));
                    hi_y = std::min(1., std::max(t0, t1));
                    if (lo_y > hi_y) continue;
                }
                for (int ix = ix0; ix <= ix1; ++ix) {
                    const double h = double(grow[ix]);
                    if (h - box.bottom + safety <= min_z + lift)
                        continue;
                    double lo = lo_y, hi = hi_y;
                    const double cell_x = origin + ix * gcell;
                    const double lower_x = cell_x - box.x_max, upper_x = cell_x + gcell - box.x_min;
                    if (inv_dx == 0.) {
                        if (a.x() < lower_x || a.x() > upper_x) continue;
                    } else {
                        const double t0 = (lower_x - a.x()) * inv_dx, t1 = (upper_x - a.x()) * inv_dx;
                        lo = std::max(lo, std::min(t0, t1));
                        hi = std::min(hi, std::max(t0, t1));
                    }
                    if (lo <= hi)
                        require(h, box.bottom, height(lo, hi));
                }
            }
        });
    }
    return lift;
}

}
