#include "Orient.hpp"
#include "Geometry.hpp"
#include <Eigen/Core>
#include <Eigen/Eigenvalues>
#include <Eigen/Geometry>
#include <ios>
#include <iomanip>
#include "TriangleMesh.hpp"
#include "Point.hpp"
#include <functional>
#include <cmath>
#include "libslic3r.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <algorithm>
#include <cstdlib>
#include <limits>
#include "Model.hpp"
#include "BoundingBox.hpp"
#include "DynamicPrintConfig.hpp"
#include <numeric>
#include <boost/log/trivial.hpp>
#include <string>
#include <sstream>
#include <ostream>
#include <tbb/parallel_for.h>
#include <vector>
#include <unordered_map>
#include <utility>

namespace Slic3r {

namespace orientation {

namespace {

struct CostItems {
    float overhang = 0.f;
    float bottom = 0.f;
    float bottom_hull = 0.f;
    float contour = 0.f;
    float area_laf = 0.f;
    float area_projected = 0.f;
    float volume = 0.f;
    float area_total = 0.f;
    float radius = 0.f;
    float height_to_bottom_hull_ratio = 0.f;
    float unprintability = 0.f;
    double float_area = 0.;
    double float_volume = 0.;
    Vec3d size{0., 0., 0.};
    bool com_stable = false;
    float com_margin = 0.f;
    Eigen::VectorXf areas_cooling;

    static std::string field_names() {
        return "                                      overhang, bottom, bothull, contour, A_laf, A_prj, unprintability";
    }
    std::string field_values() const {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(1);
        ss << overhang << ",\t" << bottom << ",\t" << bottom_hull << ",\t" << contour << ",\t" << area_laf << ",\t" << area_projected << ",\t" << unprintability;
        return ss.str();
    }
};

struct Hit {
    uint32_t cell;
    float    z;
    float    nz;
    bool operator<(const Hit &o) const {
        return cell != o.cell ? cell < o.cell : z < o.z;
    }
};

static Eigen::Matrix3f build_frame(const Vec3f &up)
{
    const Vec3f u = up.normalized();
    const Vec3f a = std::abs(u.x()) < 0.9f ? Vec3f(1.f, 0.f, 0.f) : Vec3f(0.f, 1.f, 0.f);
    const Vec3f e1 = u.cross(a).normalized();
    const Vec3f e2 = u.cross(e1);
    Eigen::Matrix3f r;
    r.row(0) = e1;
    r.row(1) = e2;
    r.row(2) = u;
    return r;
}

static float cross2d(const Vec2f &o, const Vec2f &a, const Vec2f &b)
{
    return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
}

static std::vector<Vec2f> convex_hull_2d_pts(std::vector<Vec2f> &pts)
{
    if (pts.size() < 3)
        return {};
    std::sort(pts.begin(), pts.end(), [](const Vec2f &a, const Vec2f &b) {
        return a.x() != b.x() ? a.x() < b.x() : a.y() < b.y();
    });
    pts.erase(std::unique(pts.begin(), pts.end(), [](const Vec2f &a, const Vec2f &b) {
        return std::abs(a.x() - b.x()) < 1e-4f && std::abs(a.y() - b.y()) < 1e-4f;
    }), pts.end());
    if (pts.size() < 3)
        return {};
    std::vector<Vec2f> h;
    h.reserve(pts.size() * 2);
    for (const Vec2f &p : pts) {
        while (h.size() >= 2 && cross2d(h[h.size() - 2], h.back(), p) <= 0.f)
            h.pop_back();
        h.push_back(p);
    }
    const size_t lower_sz = h.size() + 1;
    for (int i = int(pts.size()) - 2; i >= 0; --i) {
        const Vec2f &p = pts[i];
        while (h.size() >= lower_sz && cross2d(h[h.size() - 2], h.back(), p) <= 0.f)
            h.pop_back();
        h.push_back(p);
    }
    if (!h.empty())
        h.pop_back();
    return h;
}

static void eval_support_polygon(const std::vector<Vec2f> &hull, const Vec2f &com, float &hull_area, bool &stable, float &margin)
{
    hull_area = 0.f;
    stable = false;
    margin = -1e6f;
    const size_t n = hull.size();
    if (n < 3)
        return;
    double area2 = 0.;
    float min_inward = std::numeric_limits<float>::max();
    float min_dist_sq = std::numeric_limits<float>::max();
    for (size_t i = 0; i < n; ++i) {
        const Vec2f &a = hull[i];
        const Vec2f &b = hull[(i + 1) % n];
        area2 += double(a.x()) * double(b.y()) - double(b.x()) * double(a.y());
        const Vec2f ab = b - a;
        const float len2 = ab.squaredNorm();
        if (len2 < 1e-12f)
            continue;
        const float inv_len = 1.f / std::sqrt(len2);
        const Vec2f ap = com - a;
        const float signed_d = (ab.x() * ap.y() - ab.y() * ap.x()) * inv_len;
        min_inward = std::min(min_inward, signed_d);
        const float t = std::clamp(ap.dot(ab) / len2, 0.f, 1.f);
        const Vec2f diff = com - (a + t * ab);
        min_dist_sq = std::min(min_dist_sq, diff.squaredNorm());
    }
    hull_area = float(0.5 * std::abs(area2));
    if (hull_area < 1e-3f)
        return;
    if (min_inward >= 0.f) {
        stable = true;
        margin = min_inward;
    } else {
        stable = false;
        margin = -std::sqrt(min_dist_sq);
    }
}

static std::vector<Vec3f> main_facings(const std::vector<Vec3f> &normals, const std::vector<float> &areas, float steps, float spread, size_t count)
{
    struct Bucket {
        double area = 0.;
        float  largest = 0.f;
        Vec3f  normal{0.f, 0.f, 0.f};
        Vec3d  sum{0., 0., 0.};
    };
    auto key = [steps](const Vec3f &n) {
        const auto part = [steps](float v) { return int64_t(std::lround(v * steps)) + 1024; };
        return (part(n.x()) << 24) | (part(n.y()) << 12) | part(n.z());
    };
    std::unordered_map<int64_t, Bucket> buckets;
    for (size_t i = 0; i < normals.size(); ++i) {
        if (!(areas[i] > 0.f))
            continue;
        Bucket &b = buckets[key(normals[i])];
        b.area += double(areas[i]);
        if (areas[i] > b.largest) {
            b.largest = areas[i];
            b.normal  = normals[i];
        }
    }
    std::vector<std::pair<int64_t, Bucket>> top(buckets.begin(), buckets.end());
    count = std::min(count, top.size());
    std::partial_sort(top.begin(), top.begin() + count, top.end(), [](const auto &a, const auto &b) {
        return a.second.area != b.second.area ? a.second.area > b.second.area : a.first < b.first;
    });
    top.resize(count);
    buckets.clear();
    buckets.insert(top.begin(), top.end());
    const float near = std::cos(spread * float(PI) / 180.f);
    for (size_t i = 0; i < normals.size(); ++i)
        if (areas[i] > 0.f)
            if (auto it = buckets.find(key(normals[i])); it != buckets.end() && it->second.normal.dot(normals[i]) >= near)
                it->second.sum += double(areas[i]) * normals[i].cast<double>();
    std::vector<Vec3f> out;
    for (const auto &entry : top)
        if (const Vec3d &sum = buckets[entry.first].sum; sum.squaredNorm() > 0.)
            out.push_back(sum.normalized().cast<float>());
    return out;
}

}

class AutoOrienter {
public:
    OrientMesh   *orient_mesh = nullptr;
    const TriangleMesh *mesh = nullptr;
    TriangleMesh  mesh_convex_hull;
    std::vector<Vec3f> face_normals;
    std::vector<float> areas;
    std::vector<uint8_t> is_appearance;
    std::vector<Vec3f> face_normals_hull;
    std::vector<float> areas_hull;
    double total_area = 0.;
    double mesh_volume = 0.;
    double char_len = 1.;
    Vec3f  com{0.f, 0.f, 0.f};
    Eigen::Matrix3f pca_axes = Eigen::Matrix3f::Identity();
    float  bbox_area = 0.f;
    float  bbox_radius = 0.f;
    OrientParams params;
    bool has_cooling_fan = false;
    Eigen::VectorXf areas_cooling;
    std::vector<Vec3f> orientations;
    std::function<void(unsigned)> progressind;

    AutoOrienter(OrientMesh *orient_mesh_,
                 const OrientParams &params_,
                 std::function<void(unsigned)> progressind_,
                 std::function<bool(void)> stopcond_)
        : orient_mesh(orient_mesh_)
        , mesh(&orient_mesh_->mesh)
        , params(params_)
        , has_cooling_fan(orient_mesh_->has_cooling_fan)
        , progressind(std::move(progressind_))
    {
        params.ASCENT = float(std::cos(PI - orient_mesh->overhang_angle * PI / 180.));
        preprocess();
    }

    explicit AutoOrienter(const TriangleMesh *mesh_)
        : mesh(mesh_)
    {
        preprocess();
    }

    void preprocess()
    {
        const indexed_triangle_set &its = mesh->its;
        const size_t nf = its.indices.size();
        const size_t nv = its.vertices.size();
        face_normals.resize(nf);
        areas.resize(nf);
        is_appearance.resize(nf, 0);

        const BoundingBoxf3 bb = mesh->bounding_box();
        bbox_area = float(bb.area());
        bbox_radius = float(bb.radius());

        double vol6 = 0.;
        Vec3d com_vol(0., 0., 0.);
        Vec3d com_area(0., 0., 0.);
        total_area = 0.;
        const bool has_props = its.properties.size() == nf;

        for (size_t i = 0; i < nf; ++i) {
            const Vec3i32 &f = its.indices[i];
            const Vec3f &v0 = its.vertices[f[0]];
            const Vec3f &v1 = its.vertices[f[1]];
            const Vec3f &v2 = its.vertices[f[2]];
            const Vec3f c = (v1 - v0).cross(v2 - v0);
            const float len = c.norm();
            const float a = 0.5f * len;
            areas[i] = a;
            face_normals[i] = len > 1e-12f ? (c / len) : Vec3f(0.f, 0.f, 0.f);
            total_area += double(a);
            if (has_props && its.properties[i].type == EnumFaceTypes::eExteriorAppearance)
                is_appearance[i] = 1;
            const Vec3d d0 = v0.cast<double>();
            const Vec3d d1 = v1.cast<double>();
            const Vec3d d2 = v2.cast<double>();
            const double t6 = d0.dot(d1.cross(d2));
            vol6 += t6;
            com_vol += (d0 + d1 + d2) * t6;
            com_area += (d0 + d1 + d2) * (double(a) / 3.);
        }

        if (std::abs(vol6) > 1e-4) {
            mesh_volume = std::abs(vol6) / 6.;
            com = (com_vol / (4. * vol6)).cast<float>();
        } else {
            const Vec3d sz = bb.size();
            mesh_volume = std::max(1., sz.x() * sz.y() * sz.z() * 0.3);
            com = total_area > 1e-6 ? Vec3f((com_area / total_area).cast<float>()) : Vec3f(bb.center().cast<float>());
        }
        total_area = std::max(total_area, 1e-6);
        mesh_volume = std::max(mesh_volume, 0.2 * total_area);
        char_len = std::max(std::cbrt(mesh_volume), 1.0);

        if (nv >= 3) {
            Vec3d mean(0., 0., 0.);
            for (const Vec3f &v : its.vertices)
                mean += v.cast<double>();
            mean /= double(nv);
            Eigen::Matrix3d cov = Eigen::Matrix3d::Zero();
            for (const Vec3f &v : its.vertices) {
                const Vec3d d = v.cast<double>() - mean;
                cov.noalias() += d * d.transpose();
            }
            Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> eig(cov);
            if (eig.info() == Eigen::Success)
                pca_axes = eig.eigenvectors().cast<float>();
        }

        mesh_convex_hull = mesh->convex_hull_3d();
        const indexed_triangle_set &hits = mesh_convex_hull.its;
        const size_t nh = hits.indices.size();
        face_normals_hull.resize(nh);
        areas_hull.resize(nh);
        for (size_t i = 0; i < nh; ++i) {
            const Vec3i32 &f = hits.indices[i];
            const Vec3f c = (hits.vertices[f[1]] - hits.vertices[f[0]]).cross(hits.vertices[f[2]] - hits.vertices[f[0]]);
            const float len = c.norm();
            areas_hull[i] = 0.5f * len;
            face_normals_hull[i] = len > 1e-12f ? (c / len) : Vec3f(0.f, 0.f, 0.f);
        }
    }

    void collect_orientations()
    {
        orientations = { Vec3f::UnitZ() };
        auto add = [&](const Vec3f &up, float apart) {
            const float same = std::cos(apart * float(PI) / 180.f);
            if (std::none_of(orientations.begin(), orientations.end(), [&](const Vec3f &e) { return e.dot(up) > same; }))
                orientations.push_back(up);
        };
        for (const Vec3f &n : main_facings(face_normals, areas, 200.f, 0.2f, 14))
            add(-n, 0.1f);
        for (const Vec3f &n : main_facings(face_normals_hull, areas_hull, 200.f, 0.2f, 14))
            add(-n, 0.1f);
        for (int k = 0; k < 3; ++k)
            for (float side : { 1.f, -1.f }) {
                add(side * Vec3f::Unit(k), 1.f);
                add(side * pca_axes.col(k), 2.5f);
            }
        for (const Vec3f &n : main_facings(face_normals, areas, 25.f, 3.f, 8))
            add(-n, 2.5f);
        for (const Vec3f &n : main_facings(face_normals_hull, areas_hull, 25.f, 3.f, 8))
            add(-n, 2.5f);
        const int around = 20;
        for (int i = 0; i < around; ++i) {
            const float z = 1.f - 2.f * (float(i) + 0.5f) / float(around), r = std::sqrt(std::max(0.f, 1.f - z * z));
            const float turn = float(PI * (1.0 + std::sqrt(5.0))) * (float(i) + 0.5f);
            add(pca_axes * Vec3f(std::cos(turn) * r, std::sin(turn) * r, z), 2.5f);
        }
        if (progressind)
            progressind(30);
    }

    CostItems evaluate_candidate(const Vec3f &up, bool need_cooling, bool need_size) const
    {
        CostItems costs;
        costs.area_total = bbox_area;
        costs.radius = bbox_radius;
        costs.volume = float(mesh_volume);

        const indexed_triangle_set &its = mesh->its;
        const size_t nv = its.vertices.size();
        const size_t nf = its.indices.size();
        if (nv == 0 || nf == 0)
            return costs;

        const Eigen::Matrix3f R = build_frame(up);
        std::vector<Vec3f> p(nv);
        Vec3f lo = Vec3f::Constant(std::numeric_limits<float>::max());
        Vec3f hi = Vec3f::Constant(std::numeric_limits<float>::lowest());
        for (size_t v = 0; v < nv; ++v) {
            const Vec3f q = R * its.vertices[v];
            p[v] = q;
            lo = lo.cwiseMin(q);
            hi = hi.cwiseMax(q);
        }
        const float height = std::max(hi.z() - lo.z(), 1e-4f);

        if (need_size) {
            Vec3d axis;
            double angle;
            Matrix3d rot;
            Geometry::rotation_from_two_vectors(up.cast<double>(), {0., 0., 1.}, axis, angle, &rot);
            const Eigen::Matrix3f rotf = rot.cast<float>();
            Vec3f rlo = Vec3f::Constant(std::numeric_limits<float>::max());
            Vec3f rhi = Vec3f::Constant(std::numeric_limits<float>::lowest());
            for (size_t v = 0; v < nv; ++v) {
                const Vec3f q = rotf * its.vertices[v];
                rlo = rlo.cwiseMin(q);
                rhi = rhi.cwiseMax(q);
            }
            costs.size = (rhi - rlo).cast<double>();
        }

        const float first_h = params.FIRST_LAY_H;
        const float half_first_h = first_h * 0.5f;
        const float ascent = params.ASCENT;
        const float mod_cos = -0.70710678f;
        const float mod_span = std::max(mod_cos - ascent, 1e-4f);
        const float app_mul = params.APPERANCE_FACE_SUPP;

        double bed_contact = 0.;
        double ov_area = 0.;
        double marked_area = 0.;
        double mod_ov_area = 0.;
        double laf_area = 0.;

        if (need_cooling)
            costs.areas_cooling = Eigen::VectorXf::Zero(nf);

        for (size_t f = 0; f < nf; ++f) {
            const float a = areas[f];
            if (a <= 0.f)
                continue;
            const Vec3i32 &idx = its.indices[f];
            const float z0 = p[idx[0]].z() - lo.z();
            const float z1 = p[idx[1]].z() - lo.z();
            const float z2 = p[idx[2]].z() - lo.z();
            const float zmax = std::max(z0, std::max(z1, z2));
            const float nz = face_normals[f].dot(up);

            if (zmax < first_h + 0.05f && nz < -0.95f)
                bed_contact += double(a);

            if (zmax >= half_first_h - EPSILON) {
                if (nz < ascent) {
                    const double marked = is_appearance[f] ? double(a) * double(app_mul) : 0.;
                    ov_area += double(a) + marked;
                    marked_area += marked;
                } else if (nz < mod_cos) {
                    const double w = double(mod_cos - nz) / double(mod_span);
                    mod_ov_area += double(a) * w * w;
                }
                if (need_cooling && nz < -0.6427f && nz > -0.97f)
                    costs.areas_cooling[f] = a * (1.f - nz);
            }

            const float anz = std::abs(nz);
            if (anz < params.LAF_MAX && anz > params.LAF_MIN && zmax > first_h)
                laf_area += double(a);
        }

        std::vector<Vec2f> low_pts;
        low_pts.reserve(nv / 8 + 16);
        const float low_thresh = lo.z() + std::max(0.35f, first_h * 1.5f);
        for (size_t v = 0; v < nv; ++v)
            if (p[v].z() <= low_thresh)
                low_pts.emplace_back(p[v].x(), p[v].y());
        const std::vector<Vec2f> hull = convex_hull_2d_pts(low_pts);
        const Vec3f com_rot = R * com;
        eval_support_polygon(hull, Vec2f(com_rot.x(), com_rot.y()), costs.bottom_hull, costs.com_stable, costs.com_margin);

        const float dx = std::max(hi.x() - lo.x(), 1e-3f);
        const float dy = std::max(hi.y() - lo.y(), 1e-3f);
        const float pitch = std::max(0.5f, std::sqrt(dx * dy / 12000.f));
        const float inv_pitch = 1.f / pitch;
        const int nx = int(std::ceil(dx * inv_pitch)) + 1;
        const int ny = int(std::ceil(dy * inv_pitch)) + 1;

        std::vector<Hit> hits;
        hits.reserve(std::min<size_t>(nf, 65536));
        for (size_t f = 0; f < nf; ++f) {
            const float nz = face_normals[f].dot(up);
            if (std::abs(nz) < 1e-4f)
                continue;
            const Vec3i32 &idx = its.indices[f];
            const Vec3f a = p[idx[0]] - lo;
            const Vec3f b = p[idx[1]] - lo;
            const Vec3f c = p[idx[2]] - lo;
            const float minx = std::min(a.x(), std::min(b.x(), c.x()));
            const float maxx = std::max(a.x(), std::max(b.x(), c.x()));
            const float miny = std::min(a.y(), std::min(b.y(), c.y()));
            const float maxy = std::max(a.y(), std::max(b.y(), c.y()));
            const int x0 = std::max(0, int(std::ceil(minx * inv_pitch - 0.5f)));
            const int x1 = std::min(nx - 1, int(std::floor(maxx * inv_pitch - 0.5f)));
            if (x0 > x1)
                continue;
            const int y0 = std::max(0, int(std::ceil(miny * inv_pitch - 0.5f)));
            const int y1 = std::min(ny - 1, int(std::floor(maxy * inv_pitch - 0.5f)));
            if (y0 > y1)
                continue;
            const float bc_y = b.y() - c.y();
            const float cb_x = c.x() - b.x();
            const float ca_y = c.y() - a.y();
            const float ac_x = a.x() - c.x();
            const float denom = bc_y * ac_x + cb_x * (a.y() - c.y());
            if (std::abs(denom) < 1e-12f)
                continue;
            const float inv_d = 1.f / denom;
            for (int ix = x0; ix <= x1; ++ix) {
                const float px = (float(ix) + 0.5f) * pitch - c.x();
                const float l1_x = bc_y * px;
                const float l2_x = ca_y * px;
                for (int iy = y0; iy <= y1; ++iy) {
                    const float py = (float(iy) + 0.5f) * pitch - c.y();
                    const float l1 = (l1_x + cb_x * py) * inv_d;
                    if (l1 < 0.f)
                        continue;
                    const float l2 = (l2_x + ac_x * py) * inv_d;
                    if (l2 < 0.f || l1 + l2 > 1.f)
                        continue;
                    const float l3 = 1.f - l1 - l2;
                    hits.push_back({ uint32_t(ix * ny + iy), l1 * a.z() + l2 * b.z() + l3 * c.z(), nz });
                }
            }
        }
        std::sort(hits.begin(), hits.end());
        const double cell_area = double(pitch) * double(pitch);
        double support_volume = 0., support_contact = 0.;
        for (size_t i = 0; i < hits.size(); ++i) {
            const Hit &h = hits[i];
            if (h.nz >= ascent || h.z <= half_first_h)
                continue;
            const bool lowest = (i == 0 || hits[i - 1].cell != h.cell);
            support_volume += cell_area * double(lowest ? h.z : h.z - hits[i - 1].z);
            support_contact += cell_area;
            if (lowest) {
                costs.float_area += cell_area / double(std::max(0.15f, -h.nz));
                costs.float_volume += cell_area * double(h.z);
            }
        }

        costs.bottom = float(bed_contact);
        costs.overhang = float(ov_area);
        costs.contour = 4.f * std::sqrt(costs.bottom);
        costs.area_laf = float(laf_area);

        const double material = 0.15 * support_volume + 0.35 * (support_contact + marked_area);
        double cost = 1. + material / mesh_volume + 0.05 * double(height) / char_len - 0.05 * std::log1p(20. * bed_contact / total_area)
                    + 0.1 * mod_ov_area / total_area + (params.use_low_angle_face ? 0.02 * laf_area / total_area : 0.);
        if (!costs.com_stable) {
            cost += 0.50 + 0.85 * (double(-costs.com_margin) / char_len);
        } else if (costs.com_margin < 0.04f * height) {
            cost += 0.14 * (1.0 - double(costs.com_margin) / std::max(0.04 * double(height), 1e-6));
        }
        if (bed_contact < 10.0) {
            cost += 0.08;
            if (costs.bottom_hull < 100.f)
                cost += 0.25;
        }
        costs.unprintability = float(std::max(0.0, cost));
        return costs;
    }

    using Ranked = std::vector<std::pair<Vec3f, CostItems>>;

    Ranked rank(bool log, bool need_size = false)
    {
        Ranked results_vector(orientations.size());
        tbb::parallel_for(size_t(0), orientations.size(), [&](size_t i) {
            const Vec3f up = orientations[i];
            results_vector[i] = { up, evaluate_candidate(up, has_cooling_fan, need_size) };
        });

        if (log) {
            BOOST_LOG_TRIVIAL(info) << CostItems::field_names();
            std::cout << CostItems::field_names() << std::endl;
            for (const auto &entry : results_vector) {
                BOOST_LOG_TRIVIAL(info) << std::fixed << std::setprecision(4) << "orientation:" << entry.first.transpose() << ", cost:" << entry.second.field_values();
                std::cout << std::fixed << std::setprecision(4) << "orientation:" << entry.first.transpose() << ", cost:" << entry.second.field_values() << std::endl;
            }
        }
        if (progressind)
            progressind(60);

        std::sort(results_vector.begin(), results_vector.end(), [](const auto &p1, const auto &p2) {
            return p1.second.unprintability < p2.second.unprintability;
        });

        if (progressind)
            progressind(80);
        return results_vector;
    }

    static size_t best_index(const Ranked &results_vector, Vec3f &best_orientation)
    {
        if (results_vector.empty()) {
            best_orientation = Vec3f(0.f, 0.f, 1.f);
            return 0;
        }
        const Vec3f n1(0.f, 0.f, 1.f);
        best_orientation = results_vector[0].first;
        size_t best_idx = 0;
        const float best_cost = results_vector[0].second.unprintability;
        const auto kept = [&n1](const Vec3f &up) { return (up - n1).norm() < 1e-4f; };
        if (kept(best_orientation))
            return 0;
        for (size_t i = 1; i < results_vector.size(); ++i) {
            if (results_vector[i].second.unprintability - best_cost > 0.005f)
                break;
            if (kept(results_vector[i].first)) {
                best_orientation = n1;
                best_idx = i;
                break;
            }
        }
        return best_idx;
    }

    Vec3d process()
    {
        collect_orientations();
        Ranked results_vector = rank(true, false);
        Vec3f best_orientation;
        const size_t best = best_index(results_vector, best_orientation);
        if (!results_vector.empty()) {
            areas_cooling = results_vector[best].second.areas_cooling;
            BOOST_LOG_TRIVIAL(info) << std::fixed << std::setprecision(6) << "best:" << best_orientation.transpose() << ", costs:" << results_vector[best].second.field_values();
            std::cout << std::fixed << std::setprecision(6) << "best:" << best_orientation.transpose() << ", costs:" << results_vector[best].second.field_values() << std::endl;
        }
        return best_orientation.cast<double>();
    }

    Ranked candidates(size_t &best)
    {
        collect_orientations();
        Ranked ranked = rank(false, true);
        Vec3f best_orientation;
        best = best_index(ranked, best_orientation);
        return ranked;
    }

    Vec3d find_cooling_direction2(Vec3d euler_angles, const Eigen::VectorXf &areas_in, const TriangleMesh &src_mesh)
    {
        Vec3f machine_cool_dir = this->orient_mesh->cooling_direction.cast<float>();
        const size_t num_faces = areas.size();
        Vec3f best_direction = { 0.f, 0.f, 0.f };

        TriangleMesh mesh_copy = TriangleMesh(src_mesh.its);
        mesh_copy.rotate_x(euler_angles(0, 0));
        mesh_copy.rotate_y(euler_angles(1, 0));
        mesh_copy.rotate_z(euler_angles(2, 0));

        const size_t sample_nums = 180;
        std::vector<Vec3f> cool_dirs;
        cool_dirs.reserve(sample_nums);
        for (size_t i = 0; i < sample_nums; i++) {
            float angle_rad = float(i * (2.0 * PI / sample_nums));
            cool_dirs.push_back(Vec3f{ std::cos(angle_rad), std::sin(angle_rad), 0.f });
        }

        std::vector<Vec3f> face_normals_copy = its_face_normals(mesh_copy.its);
        float overhang_projected_max = 0.f;
        float overhang_projected_origin = 0.f;
        for (const Vec3f &cool_dir : cool_dirs) {
            float overhang_projected_tmp = 0.f;
            for (size_t i = 0; i < num_faces; i++) {
                if (areas_in[i] <= 0.f)
                    continue;
                float cool_dir_projection = face_normals_copy[i].dot(cool_dir);
                if (cool_dir_projection > 0.f)
                    overhang_projected_tmp += areas_in[i] * cool_dir_projection;
            }
            if (overhang_projected_tmp > overhang_projected_max) {
                overhang_projected_max = overhang_projected_tmp;
                best_direction = cool_dir;
            }
            if (cool_dir.dot(machine_cool_dir) > 0.999f)
                overhang_projected_origin = overhang_projected_tmp;
        }

        if (std::abs(overhang_projected_origin - overhang_projected_max) < 1.0f)
            best_direction = machine_cool_dir;
        BOOST_LOG_TRIVIAL(info) << "best cooling dir = " << best_direction.transpose() << "\n";
        return best_direction.cast<double>();
    }
};

static void orient_nonplanar(OrientMesh &mesh, const std::function<bool()> &stopfn)
{
    if (stopfn && stopfn())
        return;
    const Nonplanar::OrientResult res = Nonplanar::auto_orient(mesh.mesh.its, mesh.nonplanar_params);
    if (stopfn && stopfn())
        return;
    mesh.orientation     = res.chosen.up;
    mesh.rotation_matrix = Nonplanar::rotation_to_z(res.chosen.up);
    const Eigen::AngleAxisd turn(mesh.rotation_matrix);
    mesh.axis         = turn.axis();
    mesh.angle        = turn.angle();
    mesh.euler_angles = Geometry::extract_euler_angles(mesh.rotation_matrix);
    BOOST_LOG_TRIVIAL(info) << mesh.name << ": non-planar orientation " << mesh.orientation.transpose() << (res.rotated ? " (turned)" : " (kept)")
                            << ", cost " << res.chosen.cost << " against " << res.original.cost;
    const Nonplanar::OrientScore *other = &res.original;
    if (!res.rotated)
        for (const Nonplanar::OrientScore &score : res.ranked)
            if ((score.up - res.original.up).norm() > 1e-6) {
                other = &score;
                break;
            }
    char buf[256];
    if (res.rotated)
        std::snprintf(buf, sizeof(buf), "turned to up (%.2f, %.2f, %.2f): cost %.0f s against %.0f s as loaded, curved top %.0f mm2 against %.0f mm2",
                      res.chosen.up.x(), res.chosen.up.y(), res.chosen.up.z(), res.chosen.cost, other->cost, res.chosen.curved_top, other->curved_top);
    else if (other != &res.original)
        std::snprintf(buf, sizeof(buf), "kept as loaded: cost %.0f s against %.0f s for the best turn, curved top %.0f mm2", res.chosen.cost,
                      other->cost, res.chosen.curved_top);
    else
        std::snprintf(buf, sizeof(buf), "kept as loaded: no other orientation scored, cost %.0f s", res.chosen.cost);
    mesh.nonplanar_decision = buf;
}

void _orient(OrientMeshs &meshs_,
             const OrientParams &params,
             std::function<void(unsigned, std::string)> progressfn,
             std::function<bool()> stopfn)
{
    if (!params.parallel) {
        for (size_t i = 0; i != meshs_.size(); ++i) {
            auto &mesh_ = meshs_[i];
            if (progressfn)
                progressfn(i, mesh_.name);
            if (mesh_.nonplanar) {
                orient_nonplanar(mesh_, stopfn);
                continue;
            }
            AutoOrienter orienter(&mesh_, params, {}, stopfn);
            mesh_.orientation = orienter.process();
            Geometry::rotation_from_two_vectors(mesh_.orientation, { 0,0,1 }, mesh_.axis, mesh_.angle, &mesh_.rotation_matrix);
            BOOST_LOG_TRIVIAL(info) << std::fixed << std::setprecision(3) << "v,phi: " << mesh_.axis.transpose() << ", " << mesh_.angle;
        }
    } else {
        tbb::parallel_for(tbb::blocked_range<size_t>(0, meshs_.size()), [&meshs_, &params, progressfn, stopfn](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i != range.end(); ++i) {
                auto &mesh_ = meshs_[i];
                if (progressfn)
                    progressfn(i, mesh_.name);
                if (mesh_.nonplanar) {
                    orient_nonplanar(mesh_, stopfn);
                    continue;
                }
                AutoOrienter orienter(&mesh_, params, {}, stopfn);
                mesh_.orientation = orienter.process();
                Geometry::rotation_from_two_vectors(mesh_.orientation, { 0,0,1 }, mesh_.axis, mesh_.angle, &mesh_.rotation_matrix);
                mesh_.euler_angles = Geometry::extract_euler_angles(mesh_.rotation_matrix);
                if (mesh_.has_cooling_fan) {
                    mesh_.orientation_vertical = orienter.find_cooling_direction2(mesh_.euler_angles, orienter.areas_cooling, mesh_.mesh);
                    BOOST_LOG_TRIVIAL(info) << "cooling direction: " << mesh_.orientation_vertical.transpose() << "\n";
                    Geometry::rotation_from_two_vectors(mesh_.orientation_vertical, mesh_.cooling_direction, mesh_.axis_vertical, mesh_.angle_vertical, &mesh_.rotation_matrix_vertical);
                }
                BOOST_LOG_TRIVIAL(debug) << "rotation_from_two_vectors: " << mesh_.orientation << "; " << mesh_.axis << "; " << mesh_.angle << "; euler: " << mesh_.euler_angles.transpose();
            }
        });
    }
}

void orient(OrientMeshs &arrangables,
            const OrientMeshs &excludes,
            const OrientParams &params)
{
    auto &cfn = params.stopcondition;
    auto &pri = params.progressind;
    _orient(arrangables, params, pri, cfn);
}

void orient(ModelObject *obj)
{
    auto m = obj->mesh();
    AutoOrienter orienter(&m);
    Vec3d orientation = orienter.process();
    Vec3d axis;
    double angle;
    Geometry::rotation_from_two_vectors(orientation, { 0,0,1 }, axis, angle);
    obj->rotate(angle, axis);
    obj->ensure_on_bed();
}

void orient(ModelInstance *instance)
{
    auto m = instance->get_object()->mesh();
    AutoOrienter orienter(&m);
    Vec3d orientation = orienter.process();
    Vec3d axis;
    double angle;
    Matrix3d rotation_matrix;
    Geometry::rotation_from_two_vectors(orientation, { 0,0,1 }, axis, angle, &rotation_matrix);
    instance->rotate(rotation_matrix);
}

std::vector<CandidateScore> score_candidates(const TriangleMesh &mesh, double overhang_angle)
{
    OrientMesh om;
    om.mesh           = mesh;
    om.overhang_angle = overhang_angle;
    AutoOrienter      orienter(&om, OrientParams{}, {}, {});
    size_t            best = 0;
    const auto        ranked = orienter.candidates(best);

    std::vector<CandidateScore> out(ranked.size());
    for (size_t c = 0; c < ranked.size(); ++c) {
        const Vec3f &up = ranked[c].first;
        const CostItems &ci = ranked[c].second;
        CandidateScore &s = out[c];
        s.up             = up.cast<double>();
        s.original       = (up - Vec3f(0.f, 0.f, 1.f)).norm() < 1e-4f;
        s.best           = c == best;
        s.stable         = ci.com_stable;
        s.unprintability = ci.unprintability;
        s.support_area   = ci.overhang;
        s.bottom_area    = ci.bottom;
        s.float_area     = ci.float_area;
        s.float_volume   = ci.float_volume;
        s.size           = ci.size;
    }
    return out;
}

void orient_for_cooling(TriangleMesh &mesh, const FanDirection &fan_dir)
{
    Vec3f best_direction{ 0.f, 0.f, 0.f };
    Vec3f machine_cool_dir{ 0.f, 0.f, 0.f };

    if (fan_dir == FanDirection::fdUndefine)
        return;
    else if (fan_dir == FanDirection::fdRight)
        machine_cool_dir = { 1.f, 0.f, 0.f };
    else
        machine_cool_dir = { -1.f, 0.f, 0.f };

    int nfaces = mesh.facets_count();
    auto face_normals = its_face_normals(mesh.its);

    float angle_thres_high = -0.6427f;
    float angle_thres_low = -0.97f;
    Eigen::VectorXf weighted_areas = Eigen::VectorXf::Zero(nfaces);
    for (int i = 0; i < nfaces; i++) {
        float np = face_normals[i].dot(Vec3f(0.f, 0.f, 1.f));
        if (np < angle_thres_high && np > angle_thres_low)
            weighted_areas(i) = mesh.its.facet_area(i) * (1.0f - np);
    }

    const size_t sample_nums = 180;
    std::vector<Vec3f> cool_dirs;
    cool_dirs.reserve(sample_nums);
    for (size_t i = 0; i < sample_nums; i++) {
        float angle_rad = float(i * (2.0 * PI / sample_nums));
        cool_dirs.push_back(Vec3f{ std::cos(angle_rad), std::sin(angle_rad), 0.f });
    }

    float overhang_projected_max = 0.f;
    float overhang_projected_origin = 0.f;
    for (const Vec3f &cool_dir : cool_dirs) {
        float overhang_projected_tmp = 0.f;
        for (int i = 0; i < nfaces; i++) {
            if (weighted_areas[i] <= 0.f)
                continue;
            float cool_dir_projection = face_normals[i].dot(cool_dir);
            if (cool_dir_projection > 0.f)
                overhang_projected_tmp += weighted_areas[i] * cool_dir_projection;
        }
        if (overhang_projected_tmp > overhang_projected_max) {
            overhang_projected_max = overhang_projected_tmp;
            best_direction = cool_dir;
        }
        if (cool_dir.dot(machine_cool_dir) > 0.999f)
            overhang_projected_origin = overhang_projected_tmp;
    }

    if (std::abs(overhang_projected_origin - overhang_projected_max) < 1.0f)
        return;

    Vec3d axis;
    double angle;
    Matrix3d rotation_matrix;
    Geometry::rotation_from_two_vectors(best_direction.cast<double>(), machine_cool_dir.cast<double>(), axis, angle, &rotation_matrix);
    mesh.rotate(angle, axis);
}

}
}
