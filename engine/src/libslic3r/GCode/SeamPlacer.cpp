#include "SeamPlacer.hpp"
#include "SeamOcclusion.hpp"

#include "libslic3r/Point.hpp"
#include "libslic3r/AABBTreeIndirect.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Flow.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "Polygon.hpp"
#include "libslic3r/PrintBase.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Nonplanar/Repair.hpp"
#include "DynamicPrintConfig.hpp"
#include "libslic3r/libslic3r.h"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleSelector.hpp"
#include "tbb/enumerable_thread_specific.h"
#include "tbb/parallel_for.h"
#include "tbb/blocked_range.h"
#include "tbb/parallel_reduce.h"
#include "tbb/task_arena.h"
#include <ankerl/unordered_dense.h>
#include <atomic>
#include <boost/container/small_vector.hpp>
#include <boost/log/trivial.hpp>
#include <boost/format.hpp>
#include <boost/uuid/detail/sha1.hpp>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cstddef>
#include <igl/Hit.h>
#include <optional>
#include <cassert>
#include <functional>
#include <list>
#include <mutex>
#include <numeric>
#include <memory>
#include <random>
#include <algorithm>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>

#include "libslic3r/FloatLanes.hpp"
#include "libslic3r/OutlineDistancer.hpp"
#include "libslic3r/KDTreeIndirect.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Nonplanar/Multiplanar.hpp"

#include "libslic3r/Geometry/Curves.hpp"
#include "libslic3r/I18N.hpp"
#include "libslic3r/ShortEdgeCollapse.hpp"
#include "libslic3r/TriangleSetSampling.hpp"

#include "libslic3r/Utils.hpp"
#include "PreciseSeam.hpp"
#include "ThreadSeams.hpp"
#include "SeamOutline.hpp"

#if (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__) && !defined(_WIN32)
#include <immintrin.h>
#define SEAM_TREE_AVX2 __attribute__((target("avx2")))
#endif
#if defined(__GNUC__) || defined(__clang__)
#define SEAM_TREE_INLINE inline __attribute__((always_inline))
#define SEAM_TREE_NOINLINE __attribute__((noinline))
#else
#define SEAM_TREE_INLINE inline
#define SEAM_TREE_NOINLINE
#endif

#ifdef DEBUG_FILES
#include <boost/nowide/cstdio.hpp>
#include <SVG.hpp>
#endif

namespace Slic3r {

namespace SeamPlacerImpl {

template<typename T> int sgn(T val) {
  return int(T(0) < val) - int(val < T(0));
}

float gauss(float value, float mean_x_coord, float mean_value, float falloff_speed) {
  float shifted = value - mean_x_coord;
  float denominator = falloff_speed * shifted * shifted + 1.0f;
  float exponent = 1.0f / denominator;
  return mean_value * (std::exp(exponent) - 1.0f) / (std::exp(1.0f) - 1.0f);
}

float compute_angle_penalty(float ccw_angle) {
  return gauss(ccw_angle, 0.0f, 1.0f, 3.0f) +
         1.0f / (2 + std::exp(-ccw_angle));
}

class Frame {
public:
  Frame() {
    mX = Vec3f(1, 0, 0);
    mY = Vec3f(0, 1, 0);
    mZ = Vec3f(0, 0, 1);
  }

  Frame(const Vec3f &x, const Vec3f &y, const Vec3f &z) :
                                                          mX(x), mY(y), mZ(z) {
  }

  void set_from_z(const Vec3f &z) {
    mZ = z.normalized();
    Vec3f tmpZ = mZ;
    Vec3f tmpX = (std::abs(tmpZ.x()) > 0.99f) ? Vec3f(0, 1, 0) : Vec3f(1, 0, 0);
    mY = (tmpZ.cross(tmpX)).normalized();
    mX = mY.cross(tmpZ);
  }

  Vec3f to_world(const Vec3f &a) const {
    return a.x() * mX + a.y() * mY + a.z() * mZ;
  }

  Vec3f to_local(const Vec3f &a) const {
    return Vec3f(mX.dot(a), mY.dot(a), mZ.dot(a));
  }

  const Vec3f& binormal() const {
    return mX;
  }

  const Vec3f& tangent() const {
    return mY;
  }

  const Vec3f& normal() const {
    return mZ;
  }

private:
  Vec3f mX, mY, mZ;
};

Vec3f sample_sphere_uniform(const Vec2f &samples) {
  float term1 = 2.0f * float(PI) * samples.x();
  float term2 = 2.0f * sqrt(samples.y() - samples.y() * samples.y());
  return {cos(term1) * term2, sin(term1) * term2,
          1.0f - 2.0f * samples.y()};
}

Vec3f sample_hemisphere_uniform(const Vec2f &samples) {
  float term1 = 2.0f * float(PI) * samples.x();
  float term2 = 2.0f * sqrt(samples.y() - samples.y() * samples.y());
  return {cos(term1) * term2, sin(term1) * term2,
          abs(1.0f - 2.0f * samples.y())};
}

Vec3f sample_power_cosine_hemisphere(const Vec2f &samples, float power) {
  float term1 = 2.f * float(PI) * samples.x();
  float term2 = pow(samples.y(), 1.f / (power + 1.f));
  float term3 = sqrt(1.f - term2 * term2);

  return Vec3f(cos(term1) * term3, sin(term1) * term3, term2);
}

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
struct SeamRay {
  Vec3f direction;
  int count;
  int face[8], order[8];
};

extern "C" unsigned pancake_seam_weights(const float *, const void *, float, float *);
extern "C" void pancake_seam_rays(const void *, const void *, const void *, const void *, SeamRay *, SeamRay *, const float *);
#endif

class FirstHitTree {
public:
  FirstHitTree(const AABBTreeIndirect::Tree<3, float> &source, const indexed_triangle_set &its) : m_source(source), m_its(its) {
    if (source.empty())
      return;
    std::vector<BuildLeaf> leaves;
    leaves.reserve(its.indices.size());
    collect(0, leaves);
    m_leaves.reserve(leaves.size() / 4 + 1);
    m_nodes.reserve(leaves.size() / 16 + 1);
    const Eigen::AlignedBox<float, 3> box = bounds(leaves.data(), leaves.data() + leaves.size());
    m_margin = 1e-4f * (1.f + box.min().cwiseAbs().cwiseMax(box.max().cwiseAbs()).norm());
    build(leaves.data(), leaves.data() + leaves.size());
#ifdef SEAM_TREE_AVX2
    m_wide = __builtin_cpu_supports("avx2");
#endif
  }

  static constexpr int width = 8;

  struct Node {
    float side[2][3][width];
    int child[width];
    int count = 0;

    Node() {
      for (int axis = 0; axis < 3; ++axis) {
        std::fill_n(side[0][axis], width, std::numeric_limits<float>::infinity());
        std::fill_n(side[1][axis], width, -std::numeric_limits<float>::infinity());
      }
    }
  };
  struct View {
    Vec3f origin;
    std::vector<Node> groups;
  };

  void look_from(const Vec3f &origin, const Vec3f &normal, View &view) const {
    view.origin = origin;
    view.groups.clear();
    if (m_nodes.empty())
      return;
    const float behind = normal.dot(origin) - m_margin;
    const int far_side[3] = { normal.x() > 0.f, normal.y() > 0.f, normal.z() > 0.f };
    const Lanes facing[3] = { Lanes::all(normal.x()), Lanes::all(normal.y()), Lanes::all(normal.z()) }, limit = Lanes::all(behind);
    int pending[max_groups];
    int top = 0;
    pending[top++] = 0;
    while (top > 0) {
      const Node &node = m_nodes[pending[--top]];
      const Lanes reach = Lanes::load(node.side[far_side[0]][0]) * facing[0] + Lanes::load(node.side[far_side[1]][1]) * facing[1] +
                          Lanes::load(node.side[far_side[2]][2]) * facing[2];
      for (unsigned open = ~Lanes::bits(reach.below(limit)) & ((1u << node.count) - 1u); open != 0; open &= open - 1) {
        const int i = lowest_lane(open);
        bool around = node.child[i] >= 0 && int(view.groups.size()) + top < max_groups;
        for (int axis = 0; axis < 3; ++axis)
          around = around && origin[axis] >= node.side[0][axis][i] && origin[axis] <= node.side[1][axis][i];
        if (around) {
          pending[top++] = node.child[i];
          continue;
        }
        if (view.groups.empty() || view.groups.back().count == width)
          view.groups.emplace_back();
        Node &group = view.groups.back();
        for (int side = 0; side < 2; ++side)
          for (int axis = 0; axis < 3; ++axis)
            group.side[side][axis][group.count] = node.side[side][axis][i];
        group.child[group.count++] = node.child[i];
      }
    }
  }

  int first_hit(const View &view, const Vec3f &dir) const {
    if (view.groups.empty())
      return -1;
    int zero_axis = -1;
    for (int axis = 0; axis < 3; ++axis)
      if (std::abs(dir[axis]) < 1e-20f) {
        if (dir[axis] != 0.f || zero_axis >= 0) {
          igl::Hit<float> hit;
          return AABBTreeIndirect::intersect_ray_first_hit(m_its.vertices, m_its.indices, m_source, Vec3d(view.origin.cast<double>()), Vec3d(dir.cast<double>()), hit) ? hit.id : -1;
        }
        zero_axis = axis;
      }
#ifdef SEAM_TREE_AVX2
    if (m_wide)
      switch (zero_axis) {
      case 0: return trace_avx2<1, 2, 0, true>(view, dir);
      case 1: return trace_avx2<0, 2, 1, true>(view, dir);
      case 2: return trace_avx2<0, 1, 2, true>(view, dir);
      default: return trace_avx2<0, 1, 2, false>(view, dir);
      }
#endif
    switch (zero_axis) {
    case 0: return trace<1, 2, 0, true>(view, dir);
    case 1: return trace<0, 2, 1, true>(view, dir);
    case 2: return trace<0, 1, 2, true>(view, dir);
    default: return trace<0, 1, 2, false>(view, dir);
    }
  }

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
  int occluded(const View &view, const Frame &frame, const std::vector<Vec3f> &directions) const {
    static_assert(sizeof(Node) == 228 && offsetof(Node, child) == 192);
    static_assert(sizeof(Leaf) == 420 && offsetof(Leaf, face) == 352 && offsetof(Leaf, count) == 416);
    static_assert(sizeof(SeamRay) == 80 && offsetof(SeamRay, count) == 12);
    if (view.groups.empty())
      return 0;
    SeamRay rays[SeamPlacer::sqr_rays_per_sample_point * SeamPlacer::sqr_rays_per_sample_point];
    for (size_t i = 0; i < directions.size(); ++i)
      rays[i].direction = frame.to_world(directions[i]);
    pancake_seam_rays(m_nodes.data(), m_leaves.data(), view.groups.data(), view.groups.data() + view.groups.size(),
                      rays, rays + directions.size(), view.origin.data());
    int hits = 0;
    for (const SeamRay &ray : rays) {
      Best best;
      if (ray.count < 0)
        best.face = first_hit(view, ray.direction);
      else
        for (int i = 0; i < ray.count; ++i)
          confirm(ray.face[i], ray.order[i], view.origin, ray.direction, best);
      if (best.face >= 0 && its_face_normal(m_its, best.face).dot(ray.direction) <= 0)
        ++hits;
    }
    return hits;
  }
#endif

private:
  struct Leaf {
    float vertex[3][width], edge1[3][width], edge2[3][width];
    float reach[width], area[width];
    int face[width];
    int order[width];
    int count;
  };
  struct BuildLeaf {
    Eigen::AlignedBox<float, 3> box;
    Vec3f center;
    int face;
    int order;
  };
  struct Best {
    float distance = std::numeric_limits<float>::infinity();
    float limit = std::numeric_limits<float>::max();
    int order = -1;
    int face = -1;
  };

  struct Lanes {
    struct Mask {
      LaneMask low, high;

      SEAM_TREE_INLINE Mask operator&(const Mask &o) const { return { low & o.low, high & o.high }; }
      SEAM_TREE_INLINE Mask operator|(const Mask &o) const { return { low | o.low, high | o.high }; }
      SEAM_TREE_INLINE Mask operator~() const { return { ~low, ~high }; }
    };
    FloatLanes low, high;

    static SEAM_TREE_INLINE Lanes load(const float *v) { return { Eigen::Map<const FloatLanes>(v), Eigen::Map<const FloatLanes>(v + 4) }; }
    static SEAM_TREE_INLINE Lanes all(float v) { return { FloatLanes::Constant(v), FloatLanes::Constant(v) }; }
    SEAM_TREE_INLINE void store(float *v) const { Eigen::Map<FloatLanes>{ v } = low; Eigen::Map<FloatLanes>{ v + 4 } = high; }
    SEAM_TREE_INLINE Lanes operator+(const Lanes &o) const { return { low + o.low, high + o.high }; }
    SEAM_TREE_INLINE Lanes operator-(const Lanes &o) const { return { low - o.low, high - o.high }; }
    SEAM_TREE_INLINE Lanes operator*(const Lanes &o) const { return { low * o.low, high * o.high }; }
    SEAM_TREE_INLINE Lanes max(const Lanes &o) const { return { low.max(o.low), high.max(o.high) }; }
    SEAM_TREE_INLINE Lanes min(const Lanes &o) const { return { low.min(o.low), high.min(o.high) }; }
    SEAM_TREE_INLINE Lanes abs() const { return { low.abs(), high.abs() }; }
    SEAM_TREE_INLINE Mask below(const Lanes &o) const { return { lanes_below(low, o.low), lanes_below(high, o.high) }; }
    static SEAM_TREE_INLINE unsigned bits(const Mask &mask) { return lane_bits(mask.low, mask.high); }
  };

#ifdef SEAM_TREE_AVX2
  struct WideLanes {
    using Mask = unsigned;
    __m256 v;

    static SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes load(const float *p) { return { _mm256_loadu_ps(p) }; }
    static SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes all(float x) { return { _mm256_set1_ps(x) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE void store(float *p) const { _mm256_storeu_ps(p, v); }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes operator+(const WideLanes &o) const { return { _mm256_add_ps(v, o.v) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes operator-(const WideLanes &o) const { return { _mm256_sub_ps(v, o.v) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes operator*(const WideLanes &o) const { return { _mm256_mul_ps(v, o.v) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes max(const WideLanes &o) const { return { _mm256_max_ps(v, o.v) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes min(const WideLanes &o) const { return { _mm256_min_ps(v, o.v) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE WideLanes abs() const { return { _mm256_andnot_ps(_mm256_set1_ps(-0.f), v) }; }
    SEAM_TREE_AVX2 SEAM_TREE_INLINE unsigned below(const WideLanes &o) const { return unsigned(_mm256_movemask_ps(_mm256_cmp_ps(v, o.v, _CMP_LT_OQ))); }
    static SEAM_TREE_AVX2 SEAM_TREE_INLINE unsigned bits(unsigned mask) { return mask; }
  };

#endif

#define SEAM_TREE_LANES Lanes
#define SEAM_TREE_TARGET
#define SEAM_TREE_TRACE trace
#include "SeamTreeTrace.inc"
#ifdef SEAM_TREE_AVX2
#define SEAM_TREE_LANES WideLanes
#define SEAM_TREE_TARGET SEAM_TREE_AVX2
#define SEAM_TREE_TRACE trace_avx2
#include "SeamTreeTrace.inc"
#endif

  template<typename Entry>
  static void sort_far_first(Entry *begin, Entry *end) { std::sort(begin, end, [](const Entry &l, const Entry &r) { return l.t > r.t; }); }

  SEAM_TREE_NOINLINE void confirm(int face, int order, const Vec3f &origin, const Vec3f &dir, Best &best) const {
    const Vec3d origin_d = origin.cast<double>(), dir_d = dir.cast<double>();
    const auto &triangle = m_its.indices[face];
    const stl_vertex &a = m_its.vertices[triangle(0)], &b = m_its.vertices[triangle(1)], &c = m_its.vertices[triangle(2)];
    double t, u, v;
    if (!AABBTreeIndirect::detail::intersect_triangle(origin_d, dir_d, a, b, c, t, u, v, 0.000001) || !(t > 0.))
      return;
    const float distance = float(t);
    if (!(distance < best.distance || (distance == best.distance && order < best.order)) ||
        !AABBTreeIndirect::detail::ray_box_intersect_invdir(origin_d, dir_d.cwiseInverse(), m_boxes[order].template cast<double>(), 0., std::numeric_limits<double>::infinity()))
      return;
    best.distance = distance;
    best.limit = std::min(distance * 1.000001f, std::numeric_limits<float>::max());
    best.order = order;
    best.face = face;
  }

  void collect(size_t source, std::vector<BuildLeaf> &out) {
    const auto &node = m_source.node(source);
    if (node.is_leaf()) {
      out.push_back({ node.bbox, node.bbox.min() + node.bbox.max(), int(node.idx), int(out.size()) });
      m_boxes.push_back(node.bbox);
    } else {
      collect(source * 2 + 1, out);
      collect(source * 2 + 2, out);
    }
  }

  static float half_area(const Eigen::AlignedBox<float, 3> &box) {
    const Vec3f size = box.max() - box.min();
    return size.x() * size.y() + size.y() * size.z() + size.z() * size.x();
  }

  static BuildLeaf* split(BuildLeaf *begin, BuildLeaf *end, int depth) {
    BuildLeaf *const middle = begin + (end - begin) / 2;
    Eigen::AlignedBox<float, 3> centers;
    for (const BuildLeaf *leaf = begin; leaf != end; ++leaf)
      centers.extend(leaf->center);
    const Vec3f size = centers.max() - centers.min();
    const auto halve = [&](int axis) {
      std::nth_element(begin, middle, end, [axis](const BuildLeaf &l, const BuildLeaf &r) { return l.center[axis] < r.center[axis]; });
      return middle;
    };
    int widest;
    if (!(size.maxCoeff(&widest) > 0.f) || depth > max_depth)
      return halve(widest);
    constexpr int bins = 16;
    float best_cost = std::numeric_limits<float>::infinity();
    int best_axis = -1, best_bin = 0;
    const auto bin_of = [&](const BuildLeaf &leaf, int axis) {
      return std::min(int((leaf.center[axis] - centers.min()[axis]) * (float(bins) / size[axis])), bins - 1);
    };
    for (int axis = 0; axis < 3; ++axis) {
      if (!(float(bins) / size[axis] < std::numeric_limits<float>::max()))
        continue;
      Eigen::AlignedBox<float, 3> boxes[bins];
      int counts[bins] = {};
      for (const BuildLeaf *leaf = begin; leaf != end; ++leaf) {
        const int bin = bin_of(*leaf, axis);
        boxes[bin].extend(leaf->box);
        ++counts[bin];
      }
      float right_cost[bins];
      Eigen::AlignedBox<float, 3> box;
      int count = 0;
      for (int bin = bins - 1; bin > 0; --bin) {
        box.extend(boxes[bin]);
        count += counts[bin];
        right_cost[bin] = count == 0 ? 0.f : half_area(box) * float(count);
      }
      box.setEmpty();
      count = 0;
      for (int bin = 0; bin + 1 < bins; ++bin) {
        box.extend(boxes[bin]);
        count += counts[bin];
        if (count == 0 || count == end - begin)
          continue;
        const float cost = half_area(box) * float(count) + right_cost[bin + 1];
        if (cost < best_cost) {
          best_cost = cost;
          best_axis = axis;
          best_bin = bin;
        }
      }
    }
    if (best_axis < 0)
      return halve(widest);
    return std::partition(begin, end, [&](const BuildLeaf &leaf) { return bin_of(leaf, best_axis) <= best_bin; });
  }

  int build(BuildLeaf *begin, BuildLeaf *end, int depth = 0) {
    const int index = int(m_nodes.size());
    m_nodes.emplace_back();
    std::pair<BuildLeaf*, BuildLeaf*> slots[width] = { { begin, end } };
    int count = 1;
    while (count < width) {
      int widest = -1;
      float widest_area = -1.f;
      for (int i = 0; i < count; ++i)
        if (slots[i].second - slots[i].first > width) {
          const float area = half_area(bounds(slots[i].first, slots[i].second));
          if (area > widest_area) {
            widest_area = area;
            widest = i;
          }
        }
      if (widest < 0)
        break;
      BuildLeaf *const middle = split(slots[widest].first, slots[widest].second, depth);
      slots[count++] = { middle, slots[widest].second };
      slots[widest].second = middle;
    }
    m_nodes[index].count = count;
    for (int i = 0; i < count; ++i) {
      const Eigen::AlignedBox<float, 3> box = bounds(slots[i].first, slots[i].second);
      for (int axis = 0; axis < 3; ++axis) {
        m_nodes[index].side[0][axis][i] = box.min()[axis];
        m_nodes[index].side[1][axis][i] = box.max()[axis];
      }
      const int child = slots[i].second - slots[i].first > width ? build(slots[i].first, slots[i].second, depth + 1) : add_leaf(slots[i].first, slots[i].second);
      m_nodes[index].child[i] = child;
    }
    return index;
  }

  int add_leaf(const BuildLeaf *begin, const BuildLeaf *end) {
    Leaf &leaf = m_leaves.emplace_back(Leaf{});
    for (; begin != end; ++begin) {
      const int i = leaf.count++;
      const auto &triangle = m_its.indices[begin->face];
      const Vec3f vertex = m_its.vertices[triangle(0)], edge1 = m_its.vertices[triangle(1)] - vertex, edge2 = m_its.vertices[triangle(2)] - vertex;
      for (int axis = 0; axis < 3; ++axis) {
        leaf.vertex[axis][i] = vertex[axis];
        leaf.edge1[axis][i] = edge1[axis];
        leaf.edge2[axis][i] = edge2[axis];
      }
      const float length1 = edge1.lpNorm<1>(), length2 = edge2.lpNorm<1>();
      leaf.reach[i] = length1 + length2;
      leaf.area[i] = length1 * length2;
      leaf.face[i] = begin->face;
      leaf.order[i] = begin->order;
    }
    return ~int(m_leaves.size() - 1);
  }

  static Eigen::AlignedBox<float, 3> bounds(const BuildLeaf *begin, const BuildLeaf *end) {
    Eigen::AlignedBox<float, 3> box;
    for (; begin != end; ++begin)
      box.extend(begin->box);
    return box;
  }

  static constexpr int max_depth = 32;
  static constexpr int max_groups = 64;
  const AABBTreeIndirect::Tree<3, float> &m_source;
  const indexed_triangle_set &m_its;
  std::vector<Node> m_nodes;
  std::vector<Leaf> m_leaves;
  std::vector<Eigen::AlignedBox<float, 3>> m_boxes;
  float m_margin = 0.f;
#ifdef SEAM_TREE_AVX2
  bool m_wide = false;
#endif
};

class VisibilityTracer {
public:
  struct Scratch {
    std::vector<igl::Hit<float>> hits;
    FirstHitTree::View view;
  };

  VisibilityTracer(const indexed_triangle_set &triangles, size_t negative_volumes_start_index, SeamPosition seam_position)
      : m_triangles(triangles), m_negative_volumes_start_index(negative_volumes_start_index), m_seam_position(seam_position),
        m_source(AABBTreeIndirect::build_aabb_tree_over_indexed_triangle_set(m_triangles.vertices, m_triangles.indices)),
        m_first_hit_tree(m_source, m_triangles) {
    const float step_size = 1.0f / SeamPlacer::sqr_rays_per_sample_point;
    for (size_t x_idx = 0; x_idx < SeamPlacer::sqr_rays_per_sample_point; ++x_idx) {
      float sample_x = x_idx * step_size + step_size / 2.0;
      for (size_t y_idx = 0; y_idx < SeamPlacer::sqr_rays_per_sample_point; ++y_idx) {
        float sample_y = y_idx * step_size + step_size / 2.0;
        m_directions.push_back(sample_hemisphere_uniform( { sample_x, sample_y }));
      }
    }
  }
  VisibilityTracer(const VisibilityTracer&) = delete;
  VisibilityTracer& operator=(const VisibilityTracer&) = delete;

  float trace(const Vec3f &center, const Vec3f &normal, size_t triangle_index, Scratch &scratch) const {
    constexpr float decrease_step = 1.0f / (SeamPlacer::sqr_rays_per_sample_point * SeamPlacer::sqr_rays_per_sample_point);
    const bool model_contains_negative_parts = m_negative_volumes_start_index < m_triangles.indices.size();
    float result = 1.0f;
    if (m_seam_position == spAlignedBack)
      result += std::clamp((normal.dot(Vec3f(0.0f, -1.0f, 0.0f)) + 1.2f) * 0.5f, 0.0f, 1.0f);

    Frame f;
    f.set_from_z(normal);
    if (!model_contains_negative_parts)
      m_first_hit_tree.look_from(center + normal * 0.01f, normal, scratch.view);

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
    if (!model_contains_negative_parts && AABBTreeLines::PackedOutline::enabled()) {
      const int hits = m_first_hit_tree.occluded(scratch.view, f, m_directions);
      for (int i = 0; i < hits; ++i)
        result -= decrease_step;
      return result;
    }
#endif
    for (const Vec3f &dir : m_directions) {
      Vec3f final_ray_dir = (f.to_world(dir));
      if (!model_contains_negative_parts) {
        const int hit = m_first_hit_tree.first_hit(scratch.view, final_ray_dir);
        if (hit >= 0 && its_face_normal(m_triangles, hit).dot(final_ray_dir) <= 0)
          result -= decrease_step;
      } else {
        const bool casting_from_negative_volume = triangle_index >= m_negative_volumes_start_index;
        Vec3d ray_origin_d = (center + normal * 0.01f).cast<double>();
        if (casting_from_negative_volume) {
          final_ray_dir = -1.0 * final_ray_dir;
          ray_origin_d = (center - normal * 0.01f).cast<double>();
        }
        Vec3d final_ray_dir_d = final_ray_dir.cast<double>();
        if (AABBTreeIndirect::intersect_ray_all_hits(m_triangles.vertices, m_triangles.indices, m_source, ray_origin_d, final_ray_dir_d, scratch.hits)) {
          int counter = 0;
          for (int hit_index = int(scratch.hits.size()) - 1; hit_index >= 0; --hit_index) {
            Vec3f face_normal = its_face_normal(m_triangles, scratch.hits[hit_index].id);
            if (scratch.hits[hit_index].id >= int(m_negative_volumes_start_index))
              counter -= sgn(face_normal.dot(final_ray_dir));
            else
              counter += sgn(face_normal.dot(final_ray_dir));
          }
          if (counter == 0)
            result -= decrease_step;
        }
      }
    }
    return result;
  }

private:
  const indexed_triangle_set &m_triangles;
  const size_t m_negative_volumes_start_index;
  const SeamPosition m_seam_position;
  const AABBTreeIndirect::Tree<3, float> m_source;
  const FirstHitTree m_first_hit_tree;
  std::vector<Vec3f> m_directions;
};

std::vector<float> calculate_polygon_angles_at_vertices(const Polygon &polygon, const std::vector<float> &lengths,
                                                        float min_arm_length) {
  std::vector<float> result(polygon.size());

  if (polygon.size() == 1) {
    result[0] = 0.0f;
  }

  size_t idx_prev = 0;
  size_t idx_curr = 0;
  size_t idx_next = 0;

  float distance_to_prev = 0;
  float distance_to_next = 0;

  while (distance_to_prev < min_arm_length) {
    idx_prev = Slic3r::prev_idx_modulo(idx_prev, polygon.size());
    distance_to_prev += lengths[idx_prev];
  }

  for (size_t _i = 0; _i < polygon.size(); ++_i) {
    while (distance_to_prev - lengths[idx_prev] > min_arm_length) {
      distance_to_prev -= lengths[idx_prev];
      idx_prev = Slic3r::next_idx_modulo(idx_prev, polygon.size());
    }

    while (distance_to_next < min_arm_length) {
      distance_to_next += lengths[idx_next];
      idx_next = Slic3r::next_idx_modulo(idx_next, polygon.size());
    }

    const Point &p0 = polygon.points[idx_prev];
    const Point &p1 = polygon.points[idx_curr];
    const Point &p2 = polygon.points[idx_next];
    result[idx_curr] = float(angle(p1 - p0, p2 - p1));

    float curr_distance = lengths[idx_curr];
    idx_curr++;
    distance_to_prev += curr_distance;
    distance_to_next -= curr_distance;
  }

  return result;
}

struct CoordinateFunctor {
  const std::vector<Vec3f> *coordinates;
  CoordinateFunctor(const std::vector<Vec3f> *coords) :
                                                        coordinates(coords) {
  }
  CoordinateFunctor() :
                        coordinates(nullptr) {
  }

  const float& operator()(size_t idx, size_t dim) const {
    return coordinates->operator [](idx)[dim];
  }
};

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
extern "C" size_t pancake_seam_closest(const size_t *, size_t, const float *, size_t, const float *);
extern "C" int pancake_seam_nearby(const size_t *, size_t, const float *, size_t, const float *, size_t *, float);
#endif

static size_t closest_candidate(const PrintObjectSeamData::LayerSeams &layer, const Vec3f &point) {
  const auto &tree = *layer.points_tree;
#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
  if (AABBTreeLines::PackedOutline::enabled() && !tree.nodes().empty()) {
    const bool compact = !layer.compact_points.empty();
    const float *base = compact ? layer.compact_points.front().position.data() : layer.points.front().position.data();
    const size_t stride = compact ? sizeof(CompactSeamPoint) : sizeof(SeamCandidate);
    return pancake_seam_closest(tree.nodes().data(), tree.nodes().size(), base, stride, point.data());
  }
#endif
  return find_closest_point(tree, point);
}

static std::vector<size_t> nearby_candidates(const PrintObjectSeamData::LayerSeams &layer, const Vec3f &point, float radius) {
  const auto &tree = *layer.points_tree;
#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
  if (AABBTreeLines::PackedOutline::enabled() && !layer.points.empty()) {
    size_t found[64];
    const int count = pancake_seam_nearby(tree.nodes().data(), tree.nodes().size(), layer.points.front().position.data(),
                                         sizeof(SeamCandidate), point.data(), found, radius * radius);
    if (count >= 0)
      return {found, found + count};
  }
#endif
  return find_nearby_points(tree, point, radius);
}

struct Occlusion {
  struct Sample {
    Vec3f position = Vec3f::Zero();
    Vec3f normal = Vec3f::Zero();
    unsigned triangle = 0;
    bool used = false;
  };

  explicit Occlusion(size_t nodes) : tree(nodes), visibility(nodes) {
    for (std::atomic<float> &known : visibility)
      known.store(unknown, std::memory_order_relaxed);
  }

  static constexpr float unknown = -1.f;

  std::vector<Sample> tree;
  float radius = 0.f;
  indexed_triangle_set triangles;
  size_t negative_volumes_start_index = 0;
  SeamPosition seam_position = spAligned;
  mutable std::vector<std::atomic<float>> visibility;
};

struct GlobalModelInfo {
  std::shared_ptr<const Occlusion> occlusion;
  mutable std::unique_ptr<const VisibilityTracer> tracer;
  mutable std::once_flag tracer_built;

  indexed_triangle_set enforcers;
  indexed_triangle_set blockers;
  AABBTreeIndirect::Tree<3, float> enforcers_tree;
  AABBTreeIndirect::Tree<3, float> blockers_tree;

  std::vector<const ModelVolume*> precise_seam_strong_volumes;
  std::vector<const ModelVolume*> precise_seam_weak_volumes;

  PreciseSeam::ModifierRegionsCache precise_seam_slices;

  bool is_enforced(const Vec3f &position, float radius) const {
    if (enforcers.empty()) {
      return false;
    }
    float radius_sqr = radius * radius;
    return AABBTreeIndirect::is_any_triangle_in_radius(enforcers.vertices, enforcers.indices,
                                                       enforcers_tree, position, radius_sqr);
  }

  bool is_blocked(const Vec3f &position, float radius) const {
    if (blockers.empty()) {
      return false;
    }
    float radius_sqr = radius * radius;
    return AABBTreeIndirect::is_any_triangle_in_radius(blockers.vertices, blockers.indices,
                                                       blockers_tree, position, radius_sqr);
  }

  struct NearbySamples {
    struct alignas(64) Block {
      float position[3][16], normal[3][16];
      const Occlusion::Sample *samples[16];
    };
    struct Cell {
      size_t begin, end;
    };
    ankerl::unordered_dense::map<uint64_t, Cell> cells;
    std::vector<Block> blocks;
    VisibilityTracer::Scratch scratch;
  };

  NearbySamples::Cell collect_nearby_samples(const Vec3f &center, float reach, std::vector<NearbySamples::Block> &blocks) const {
    const std::vector<Occlusion::Sample> &tree = occlusion->tree;
    const float search_radius = reach * reach * 1.0001f + float(EPSILON);

    const size_t begin = blocks.size();
    size_t lane = 0;
    struct Pending { size_t node; int axis; };
    Pending pending[64];
    int top = 0;
    pending[top++] = { 0, 0 };
    while (top > 0) {
      const auto [node, axis] = pending[--top];
      if (node >= tree.size() || !tree[node].used)
        continue;
      const Occlusion::Sample &sample = tree[node];
      const Vec3f offset = center - sample.position;
      if (offset.squaredNorm() < search_radius) {
        if (lane == 0) {
          blocks.emplace_back();
          std::fill_n(blocks.back().position[0], 16, std::numeric_limits<float>::infinity());
        }
        for (int dim = 0; dim < 3; ++dim) {
          blocks.back().position[dim][lane] = sample.position[dim];
          blocks.back().normal[dim][lane] = sample.normal[dim];
        }
        blocks.back().samples[lane] = &sample;
        lane = (lane + 1) % 16;
      }
      const float along = offset[axis];
      const bool both = along * along < search_radius;
      const int next_axis = axis == 2 ? 0 : axis + 1;
      if (both || along > 0.f)
        pending[top++] = { node * 2 + 2, next_axis };
      if (both || !(along > 0.f))
        pending[top++] = { node * 2 + 1, next_axis };
    }
    return { begin, blocks.size() };
  }

  float sample_visibility(const Occlusion::Sample &sample, VisibilityTracer::Scratch &scratch) const {
    std::atomic<float> &known = occlusion->visibility[&sample - occlusion->tree.data()];
    float value = known.load(std::memory_order_relaxed);
    if (value == Occlusion::unknown) {
      std::call_once(tracer_built, [this]() {
        tracer = std::make_unique<const VisibilityTracer>(occlusion->triangles, occlusion->negative_volumes_start_index, occlusion->seam_position);
      });
      value = tracer->trace(sample.position, sample.normal, sample.triangle, scratch);
      known.store(value, std::memory_order_relaxed);
    }
    return value;
  }

  float calculate_point_visibility(const Vec3f &position, NearbySamples &nearby) const {
    if (occlusion == nullptr || occlusion->tree.empty())
      return 1.0f;
    const float radius = occlusion->radius;
    const float radius_squared = radius * radius;
    const float cell_size = 0.5f * radius;

    int64_t index[3];
    Vec3f center;
    for (int axis = 0; axis < 3; ++axis) {
      index[axis] = int64_t(std::floor(position[axis] / cell_size));
      center[axis] = (float(index[axis]) + 0.5f) * cell_size;
    }
    constexpr uint64_t axis_mask = (uint64_t(1) << 21) - 1;
    const uint64_t key = (uint64_t(index[0]) & axis_mask) | (uint64_t(index[1]) & axis_mask) << 21 | (uint64_t(index[2]) & axis_mask) << 42;
    const auto [cell, added] = nearby.cells.try_emplace(key);
    if (added)
      cell->second = collect_nearby_samples(center, radius + 0.88f * cell_size + 0.001f, nearby.blocks);

    bool found = false;
    float total_weight = 0, total_visibility = 0;
#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
    static_assert(offsetof(NearbySamples::Block, normal) == 192);
    const bool packed = AABBTreeLines::PackedOutline::enabled();
#endif
    for (size_t block_idx = cell->second.begin; block_idx < cell->second.end; ++block_idx) {
      const auto &block = nearby.blocks[block_idx];
#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
      if (packed) {
        float weights[16];
        for (unsigned open = pancake_seam_weights(position.data(), &block, radius, weights); open; open &= open - 1) {
          const int lane = lowest_lane(open);
          found = true;
          total_visibility += weights[lane] * sample_visibility(*block.samples[lane], nearby.scratch);
          total_weight += weights[lane];
        }
        continue;
      }
#endif
      for (int base = 0; base < 16; base += 4) {
        const auto offset = [&](int axis) -> FloatLanes {
          return FloatLanes::Constant(position[axis]) - Eigen::Map<const FloatLanes>(block.position[axis] + base);
        };
        const FloatLanes x = offset(0), y = offset(1), z = offset(2);
        const auto close = lanes_below(x * x + y * y + z * z, FloatLanes::Constant(radius_squared * 1.0001f)).bits();
        for (unsigned open = close; open; open &= open - 1) {
          const Occlusion::Sample &sample = *block.samples[base + lowest_lane(open)];
          const Vec3f delta = position - sample.position;
          if (!(delta.x() * delta.x() + delta.y() * delta.y() + delta.z() * delta.z() < radius_squared))
            continue;
          found = true;
          float weight = radius - std::abs(delta.dot(sample.normal));
          weight += radius - delta.norm();
          total_visibility += weight * sample_visibility(sample, nearby.scratch);
          total_weight += weight;
        }
      }
    }
    if (!found)
      return 1.0f;

    return total_visibility / total_weight;
  }

#ifdef DEBUG_FILES
  void debug_export(const indexed_triangle_set &obj_mesh) const {

    indexed_triangle_set divided_mesh = obj_mesh;
    Slic3r::CNumericLocalesSetter locales_setter;
    NearbySamples nearby;

    {
      auto filename = debug_out_path("visiblity.obj");
      FILE *fp = boost::nowide::fopen(filename.c_str(), "w");
      if (fp == nullptr) {
        BOOST_LOG_TRIVIAL(error)
            << "stl_write_obj: Couldn't open " << filename << " for writing";
        return;
      }

      for (size_t i = 0; i < divided_mesh.vertices.size(); ++i) {
        float visibility = calculate_point_visibility(divided_mesh.vertices[i], nearby);
        Vec3f color = value_to_rgbf(0.0f, 1.0f, visibility);
        fprintf(fp, "v %f %f %f  %f %f %f\n",
                divided_mesh.vertices[i](0), divided_mesh.vertices[i](1), divided_mesh.vertices[i](2),
                color(0), color(1), color(2));
      }
      for (size_t i = 0; i < divided_mesh.indices.size(); ++i)
        fprintf(fp, "f %d %d %d\n", divided_mesh.indices[i][0] + 1, divided_mesh.indices[i][1] + 1,
                divided_mesh.indices[i][2] + 1);
      fclose(fp);
    }

    {
      auto filename = debug_out_path("visiblity_samples.obj");
      FILE *fp = boost::nowide::fopen(filename.c_str(), "w");
      if (fp == nullptr) {
        BOOST_LOG_TRIVIAL(error)
            << "stl_write_obj: Couldn't open " << filename << " for writing";
        return;
      }

      for (const Occlusion::Sample &sample : occlusion->tree) {
        if (!sample.used)
          continue;
        Vec3f color = value_to_rgbf(0.0f, 1.0f, sample_visibility(sample, nearby.scratch));
        fprintf(fp, "v %f %f %f  %f %f %f\n",
                sample.position(0), sample.position(1), sample.position(2),
                color(0), color(1), color(2));
      }
      fclose(fp);
    }

  }
#endif
}
;

Polygons extract_perimeter_polygons(const Layer *layer, std::vector<const LayerRegion*> &corresponding_regions_out,
                                   bool has_precise_seam_modifiers) {
  const auto *hints = layer->object()->nonplanar_repair();
  const bool native = hints != nullptr && hints->curved_finish != Nonplanar::RepairHints::CurvedFinish::Blended;
  const auto projected = [native](const ExtrusionEntity &entity) {
    if (native) return false;
    if (const auto *path = dynamic_cast<const ExtrusionPath *>(&entity))
      return path->nonplanar_source;
    const ExtrusionPaths *paths = nullptr;
    if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(&entity))
      paths = &loop->paths;
    else if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(&entity))
      paths = &multi->paths;
    return paths != nullptr && std::any_of(paths->begin(), paths->end(), [](const ExtrusionPath &path) { return path.nonplanar_source; });
  };
  Polygons polygons;
  for (const LayerRegion *layer_region : layer->regions()) {
    for (const ExtrusionEntity *ex_entity : layer_region->perimeters.entities) {
      if (ex_entity->is_collection()) {
        const size_t collection_begin = polygons.size();
        for (const ExtrusionEntity *perimeter : static_cast<const ExtrusionEntityCollection*>(ex_entity)->entities) {
          ExtrusionRole role = perimeter->role();
          if (perimeter->is_loop()) {
            for (const ExtrusionPath &path : static_cast<const ExtrusionLoop*>(perimeter)->paths) {
              if (path.role() == ExtrusionRole::erExternalPerimeter) {
                role = ExtrusionRole::erExternalPerimeter;
              }
            }
            if (perimeter->inset_idx == 0)
              role = ExtrusionRole::erExternalPerimeter;
          }

          if (projected(*perimeter))
            continue;
          if (role == ExtrusionRole::erExternalPerimeter) {
            Points p;
            perimeter->collect_points(p);
            polygons.emplace_back(std::move(p));
            corresponding_regions_out.push_back(layer_region);
          }
        }
        if (polygons.size() == collection_begin) {
          Points p;
          for (const ExtrusionEntity *perimeter : static_cast<const ExtrusionEntityCollection *>(ex_entity)->entities)
            if (!projected(*perimeter))
              perimeter->collect_points(p);
          if (p.empty())
            continue;
          polygons.emplace_back(std::move(p));
          corresponding_regions_out.push_back(layer_region);
        }
      } else {
        if (projected(*ex_entity))
          continue;
        Points p;
        ex_entity->collect_points(p);
        polygons.emplace_back(std::move(p));
        corresponding_regions_out.push_back(layer_region);
      }
    }
  }

  if (has_precise_seam_modifiers) {
    for (Polygon &polygon : polygons) {
      polygon.points.erase(std::unique(polygon.points.begin(), polygon.points.end()), polygon.points.end());
      while (polygon.size() > 1 && polygon.points.front() == polygon.points.back())
        polygon.points.pop_back();
    }
  }

  if (polygons.empty()) {
    polygons.emplace_back(Points{ { 0, 0 } });
    corresponding_regions_out.push_back(nullptr);
  }

  return polygons;
}

void add_load_penalty(PrintObjectSeamData::LayerSeams &layer, const OutlineDistancer<Linef> &outline) {
  constexpr double reach = 3.0;
  constexpr double farthest = 50.0;
  for (const Perimeter &perimeter : layer.perimeters) {
    const size_t count = perimeter.end_index - perimeter.start_index;
    const auto at = [&](size_t i) -> Vec2d {
      return layer.points[perimeter.start_index + i % count].position.head<2>().cast<double>();
    };
    double length = 0.0;
    for (size_t i = 0; i < count; ++i)
      length += (at(i + 1) - at(i)).norm();
    const double arm = std::min(reach, length / 6.0);
    const auto walk = [&](size_t i, size_t step) -> Vec2d {
      const Vec2d from = at(i);
      double left = arm;
      for (size_t n = 0; n < count; ++n, i += step) {
        const Vec2d a = at(i), b = at(i + step);
        const double edge = (b - a).norm();
        if (edge > left)
          return a + (b - a) * (left / edge) - from;
        left -= edge;
      }
      return Vec2d::Zero();
    };
    std::vector<double> depth(count, 0.0), turn(count, 0.0);
    for (size_t i = 0; i < count; ++i) {
      const Vec2d here = at(i), in = -walk(i, count - 1), out = walk(i, 1);
      if ((in + out).squaredNorm() < EPSILON)
        continue;
      const Vec2d right = Vec2d((in + out).y(), -(in + out).x()).normalized() * farthest;
      const auto wall_behind = [&](const Vec2d &towards) {
        const auto hits = outline.intersections_with_line<true>(Linef(here, here + towards));
        return hits.empty() ? farthest : (hits.front().first - here).norm();
      };
      const double to_right = wall_behind(right), to_left = wall_behind(-right);
      depth[i] = std::max(to_right, to_left);
      turn[i] = std::atan2(cross2(in, out), in.dot(out)) * (to_left > to_right ? 1.0 : -1.0);
    }
    const double deepest = std::max(EPSILON, *std::max_element(depth.begin(), depth.end()));
    for (size_t i = 0; i < count; ++i) {
      const double outside_corner = std::clamp(turn[i] / Geometry::deg2rad(60.0), 0.0, 1.0);
      layer.points[perimeter.start_index + i].visibility +=
          float((1.0 - outside_corner) * (2.0 - depth[i] / deepest) + 4.0 * std::max(0.0, -turn[i]));
    }
  }
}

void process_perimeter_polygon(const Polygon &orig_polygon, float z_coord, const LayerRegion *region,
                               const GlobalModelInfo &global_model_info, PrintObjectSeamData::LayerSeams &result,
                               PreciseSeam::PreciseSeamWarnings* warnings = nullptr) {
  if (orig_polygon.size() == 0) {
    return;
  }
  Polygon polygon = orig_polygon;
  bool was_clockwise = polygon.make_counter_clockwise();

  const Layer* layer = region ? region->layer() : nullptr;

  const auto& strong_volumes = global_model_info.precise_seam_strong_volumes;
  const auto& weak_volumes = global_model_info.precise_seam_weak_volumes;

  std::optional<Point> seam_point;
  std::vector<PreciseSeam::WeakModifierSegment> weak_segments;
  if (layer != nullptr && (!strong_volumes.empty() || !weak_volumes.empty())) {
    const PreciseSeam::PreparedPerimeter prepared(polygon);
    seam_point = PreciseSeam::insert_strong_seam_point(
        strong_volumes, polygon, prepared, layer, global_model_info.precise_seam_slices, warnings);
    if (!seam_point.has_value())
      weak_segments = PreciseSeam::collect_weak_modifier_segments(
          weak_volumes, polygon, prepared, layer, global_model_info.precise_seam_slices, warnings);
  }

  std::optional<Vec3f> inserted_seam_position;
  if (seam_point.has_value()) {
    Vec2f unscaled_p = unscale(seam_point.value()).cast<float>();
    inserted_seam_position = Vec3f(unscaled_p.x(), unscaled_p.y(), z_coord);
  }

  float angle_arm_len = region != nullptr ? region->flow(FlowRole::frExternalPerimeter).nozzle_diameter() : 0.5f;

  std::vector<float> lengths { };
  for (size_t point_idx = 0; point_idx < polygon.size() - 1; ++point_idx) {
    lengths.push_back((unscale(polygon[point_idx]) - unscale(polygon[point_idx + 1])).norm());
  }
  lengths.push_back(std::max((unscale(polygon[0]) - unscale(polygon[polygon.size() - 1])).norm(), 0.1));
  std::vector<float> polygon_angles = calculate_polygon_angles_at_vertices(polygon, lengths,
                                                                           angle_arm_len);

  result.perimeters.push_back( { });
  Perimeter &perimeter = result.perimeters.back();

  std::queue<Vec3f> orig_polygon_points { };
  for (size_t index = 0; index < polygon.size(); ++index) {
    Vec2f unscaled_p = unscale(polygon[index]).cast<float>();
    orig_polygon_points.emplace(unscaled_p.x(), unscaled_p.y(), z_coord);
  }
  Vec3f first = orig_polygon_points.front();
  std::queue<Vec3f> oversampled_points { };
  size_t orig_angle_index = 0;
  perimeter.start_index = result.points.size();
  perimeter.flow_width = region != nullptr ? region->flow(FlowRole::frExternalPerimeter).width() : 0.0f;
  const bool strong = layer != nullptr && layer->object()->config().seam_position.value == spStrongest;
  bool some_point_enforced = false;
  while (!orig_polygon_points.empty() || !oversampled_points.empty()) {
    EnforcedBlockedSeamPoint type = EnforcedBlockedSeamPoint::Neutral;
    Vec3f position;
    float local_ccw_angle = 0;
    bool orig_point = false;
    if (!oversampled_points.empty()) {
      position = oversampled_points.front();
      oversampled_points.pop();
    } else {
      position = orig_polygon_points.front();
      orig_polygon_points.pop();
      local_ccw_angle = was_clockwise ? -polygon_angles[orig_angle_index] : polygon_angles[orig_angle_index];
      orig_angle_index++;
      orig_point = true;
    }

    if (global_model_info.is_enforced(position, perimeter.flow_width)) {
      type = EnforcedBlockedSeamPoint::Enforced;
    }

    if (global_model_info.is_blocked(position, perimeter.flow_width)) {
      type = EnforcedBlockedSeamPoint::Blocked;
    }
    some_point_enforced = some_point_enforced || type == EnforcedBlockedSeamPoint::Enforced;

    if (orig_point) {
      Vec3f pos_of_next = orig_polygon_points.empty() ? first : orig_polygon_points.front();
      float distance_to_next = (position - pos_of_next).norm();
      const bool near_enforcer = global_model_info.is_enforced(position, distance_to_next);
      if (near_enforcer || strong) {
        Vec3f vec_to_next = (pos_of_next - position).normalized();
        float step_size = near_enforcer ? SeamPlacer::enforcer_oversampling_distance : 1.0f;
        float step = step_size;
        while (step < distance_to_next) {
          oversampled_points.push(position + vec_to_next * step);
          step += step_size;
        }
      }
    }

    result.points.emplace_back(position, perimeter, local_ccw_angle, type);
  }

  perimeter.end_index = result.points.size();

  if (!inserted_seam_position.has_value() && !weak_segments.empty()) {
    PreciseSeam::apply_weak_modifiers_to_perimeter(
        weak_segments, result, perimeter, some_point_enforced);
  }

  if (some_point_enforced) {
    size_t perimeter_size = perimeter.end_index - perimeter.start_index;
    const auto next_index = [&](size_t idx) {
      return perimeter.start_index + Slic3r::next_idx_modulo(idx - perimeter.start_index, perimeter_size);
    };

    std::vector<size_t> patches_starts_ends;
    for (size_t i = perimeter.start_index; i < perimeter.end_index; ++i) {
      if (result.points[i].type != EnforcedBlockedSeamPoint::Enforced &&
          result.points[next_index(i)].type == EnforcedBlockedSeamPoint::Enforced) {
        patches_starts_ends.push_back(next_index(i));
      }
      if (result.points[i].type == EnforcedBlockedSeamPoint::Enforced &&
          result.points[next_index(i)].type != EnforcedBlockedSeamPoint::Enforced) {
        patches_starts_ends.push_back(next_index(i));
      }
    }
    if (!patches_starts_ends.empty()) {
      assert(patches_starts_ends.size() % 2 == 0);
      bool start_on_second = false;
      if (result.points[patches_starts_ends[0]].type != EnforcedBlockedSeamPoint::Enforced) {
        start_on_second = true;
        patches_starts_ends.push_back(patches_starts_ends[0]);
      }
      std::pair<size_t, size_t> longest_patch { 0, 0 };
      auto patch_len = [perimeter_size](const std::pair<size_t, size_t> &start_end) {
        if (start_end.second < start_end.first) {
          return perimeter_size - (start_end.first - start_end.second);
        } else {
          return start_end.second - start_end.first;
        }
      };
      for (size_t patch_idx = start_on_second ? 1 : 0; patch_idx < patches_starts_ends.size(); patch_idx += 2) {
        std::pair<size_t, size_t> current_patch { patches_starts_ends[patch_idx], patches_starts_ends[patch_idx
                                                                                                    + 1] };
        if (patch_len(longest_patch) < patch_len(current_patch)) {
          longest_patch = current_patch;
        }
      }
      std::vector<size_t> viable_points_indices;
      std::vector<size_t> large_angle_points_indices;
      for (size_t point_idx = longest_patch.first; point_idx != longest_patch.second;
           point_idx = next_index(point_idx)) {
        viable_points_indices.push_back(point_idx);
        if (std::abs(result.points[point_idx].local_ccw_angle)
            > SeamPlacer::sharp_angle_snapping_threshold) {
          large_angle_points_indices.push_back(point_idx);
        }
      }
      assert(viable_points_indices.size() > 0);
      if (large_angle_points_indices.empty()) {
        size_t central_idx = viable_points_indices[viable_points_indices.size() / 2];
        result.points[central_idx].central_enforcer = true;
      } else {
        size_t central_idx = large_angle_points_indices.size() / 2;
        result.points[large_angle_points_indices[central_idx]].central_enforcer = true;
      }
    }
  }

  if (inserted_seam_position.has_value()) {
    for (size_t i = perimeter.start_index; i < perimeter.end_index; ++i) {
      if (result.points[i].position == inserted_seam_position.value()) {
        result.points[i].type = EnforcedBlockedSeamPoint::Enforced;
        result.points[i].central_enforcer = true;
        perimeter.precise_seam_point = inserted_seam_position;
        perimeter.precise_seam_index = i;
      } else {
        result.points[i].type = EnforcedBlockedSeamPoint::Blocked;
        result.points[i].central_enforcer = false;
      }
    }
  }

}

static constexpr size_t occlusion_cache_capacity = 128;

static bool saves_memory(const PrintObject &object) { return object.print()->memory_use() == Print::MemoryUse::Low; }

struct OcclusionKey {
  boost::uuids::detail::sha1::digest_type digest{};
  size_t vertices{0};
  size_t indices{0};
  bool operator==(const OcclusionKey &o) const {
    return vertices == o.vertices && indices == o.indices &&
           std::memcmp(digest, o.digest, sizeof(digest)) == 0;
  }
};

struct CachedOcclusion {
  OcclusionKey key;
  std::shared_ptr<const Occlusion> occlusion;
};
static std::mutex occlusion_mutex;
static std::list<CachedOcclusion> occlusion_cache;

static OcclusionKey make_occlusion_key(const PrintObject *po, SeamPosition seam_position) {
  OcclusionKey key;
  boost::uuids::detail::sha1 sha1;
  const Transform3d trafo = po->trafo_sliced();
  sha1.process_bytes(trafo.data(), 16 * sizeof(double));
  sha1.process_bytes(&seam_position, sizeof(seam_position));
  for (const ModelVolume *model_volume : po->model_object()->volumes)
    if (model_volume->type() == ModelVolumeType::MODEL_PART || model_volume->type() == ModelVolumeType::NEGATIVE_VOLUME) {
      const indexed_triangle_set &its = model_volume->mesh().its;
      const Transform3d &m = model_volume->get_matrix();
      const char type_byte = char(model_volume->type());
      sha1.process_bytes(&type_byte, 1);
      sha1.process_bytes(m.data(), 16 * sizeof(double));
      const size_t sizes[2] = { its.vertices.size(), its.indices.size() };
      sha1.process_bytes(sizes, sizeof(sizes));
      if (!its.vertices.empty())
        sha1.process_bytes(its.vertices.data(), its.vertices.size() * sizeof(stl_vertex));
      if (!its.indices.empty())
        sha1.process_bytes(its.indices.data(), its.indices.size() * sizeof(stl_triangle_vertex_indices));
      key.vertices += its.vertices.size();
      key.indices += its.indices.size();
    }
  sha1.get_digest(key.digest);
  return key;
}

void compute_global_occlusion(GlobalModelInfo &result, const PrintObject *po,
                              std::function<void(void)> throw_if_canceled,
                              SeamPosition seam_position = spAligned,
                              bool store_in_cache = true,
                              bool evict_on_hit = false,
                              const OcclusionKey *precomputed_key = nullptr) {
  const OcclusionKey key = precomputed_key != nullptr ? *precomputed_key : make_occlusion_key(po, seam_position);
  {
    std::lock_guard<std::mutex> lock(occlusion_mutex);
    for (auto it = occlusion_cache.begin(); it != occlusion_cache.end(); ++ it)
      if (it->key == key) {
        if (evict_on_hit) {
          result.occlusion = std::move(it->occlusion);
          occlusion_cache.erase(it);
        } else {
          occlusion_cache.splice(occlusion_cache.begin(), occlusion_cache, it);
          result.occlusion = occlusion_cache.front().occlusion;
        }
        BOOST_LOG_TRIVIAL(debug) << "SeamPlacer: occlusion of an unchanged object reused";
        return;
      }
  }

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: gather occlusion meshes: start";
  auto obj_transform = po->trafo_sliced();
  indexed_triangle_set triangle_set;
  indexed_triangle_set negative_volumes_set;
  for (const ModelVolume *model_volume : po->model_object()->volumes) {
    if (model_volume->type() == ModelVolumeType::MODEL_PART
        || model_volume->type() == ModelVolumeType::NEGATIVE_VOLUME) {
      auto model_transformation = model_volume->get_matrix();
      indexed_triangle_set model_its = model_volume->mesh().its;
      its_transform(model_its, model_transformation, true);
      if (model_volume->type() == ModelVolumeType::MODEL_PART) {
        its_merge(triangle_set, model_its);
      } else {
        its_merge(negative_volumes_set, model_its);
      }
    }
  }
  throw_if_canceled();

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: gather occlusion meshes: end";

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: decimate: start";
  its_short_edge_collpase(triangle_set, SeamPlacer::fast_decimation_triangle_count_target);
  its_short_edge_collpase(negative_volumes_set, SeamPlacer::fast_decimation_triangle_count_target);

  size_t negative_volumes_start_index = triangle_set.indices.size();
  its_merge(triangle_set, negative_volumes_set);
  its_transform(triangle_set, obj_transform, true);
  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: decimate: end";

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: Compute visibility sample points: start";

  const TriangleSetSamples mesh_samples = sample_its_uniform_parallel(SeamPlacer::raycasting_visibility_samples_count,
                                                                      triangle_set);
  if (mesh_samples.positions.empty())
    return;
  const KDTreeIndirect<3, float, CoordinateFunctor> samples_tree(CoordinateFunctor(&mesh_samples.positions), mesh_samples.positions.size());

  float probability = 0.9f;
  float samples = 4;
  float density = SeamPlacer::raycasting_visibility_samples_count / mesh_samples.total_area;
  float search_area = samples / (-logf(probability) * density);
  float search_radius = sqrt(search_area / PI);

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: Compute visiblity sample points: end";
  throw_if_canceled();

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: Mesh sample raidus: " << search_radius;

  auto occlusion = std::make_shared<Occlusion>(samples_tree.nodes().size());
  occlusion->radius = search_radius;
  occlusion->triangles = std::move(triangle_set);
  occlusion->negative_volumes_start_index = negative_volumes_start_index;
  occlusion->seam_position = seam_position;
  for (size_t node = 0; node < occlusion->tree.size(); ++node)
    if (const size_t sample = samples_tree.nodes()[node]; sample != samples_tree.npos)
      occlusion->tree[node] = { mesh_samples.positions[sample], mesh_samples.normals[sample], unsigned(mesh_samples.triangle_indices[sample]), true };
  throw_if_canceled();
  if (store_in_cache) {
    std::lock_guard<std::mutex> lock(occlusion_mutex);
    occlusion_cache.push_front({ key, occlusion });
    if (occlusion_cache.size() > (saves_memory(*po) ? 1 : occlusion_cache_capacity))
      occlusion_cache.pop_back();
  }
  result.occlusion = std::move(occlusion);
#ifdef DEBUG_FILES
  result.debug_export(result.occlusion->triangles);
#endif
}

void gather_enforcers_blockers(GlobalModelInfo &result, const PrintObject *po) {
  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: build AABB trees for raycasting enforcers/blockers: start";

  auto obj_transform = po->trafo_sliced();

  for (const ModelVolume *mv : po->model_object()->volumes) {
    if (!mv->is_model_part() && !mv->is_negative_volume())
      continue;
    if (mv->is_seam_painted()) {
      auto model_transformation = obj_transform * mv->get_matrix();

      indexed_triangle_set enforcers = mv->seam_facets.get_facets(*mv, EnforcerBlockerType::ENFORCER);
      its_transform(enforcers, model_transformation, true);
      its_merge(result.enforcers, enforcers);

      indexed_triangle_set blockers = mv->seam_facets.get_facets(*mv, EnforcerBlockerType::BLOCKER);
      its_transform(blockers, model_transformation, true);
      its_merge(result.blockers, blockers);
    }
  }
  its_merge(result.enforcers, Nonplanar::route_cut_enforcers(*po));

  result.enforcers_tree = AABBTreeIndirect::build_aabb_tree_over_indexed_triangle_set(result.enforcers.vertices,
                                                                                      result.enforcers.indices);
  result.blockers_tree = AABBTreeIndirect::build_aabb_tree_over_indexed_triangle_set(result.blockers.vertices,
                                                                                     result.blockers.indices);

  BOOST_LOG_TRIVIAL(debug)
      << "SeamPlacer: build AABB trees for raycasting enforcers/blockers: end";
}

struct SeamComparator {
  SeamPosition setup;
  float angle_importance;
  explicit SeamComparator(SeamPosition setup) :
                                                setup(setup) {
    angle_importance =
        setup == spNearest ? SeamPlacer::angle_importance_nearest : SeamPlacer::angle_importance_aligned;
  }

  bool is_first_better(const SeamCandidate &a, const SeamCandidate &b, const Vec2f &preffered_location = Vec2f { 0.0f,
                                                                                                               0.0f }) const {
    if ((setup == SeamPosition::spAligned || setup == SeamPosition::spAlignedBack) && a.central_enforcer != b.central_enforcer) {
      return a.central_enforcer;
    }

    if (a.type != b.type) {
      return a.type > b.type;
    }

    if (a.overhang > 0.0f || b.overhang > 0.0f) {
      return a.overhang < b.overhang;
    }

    if (a.embedded_distance < -0.5f && b.embedded_distance > -0.5f) {
      return true;
    }
    if (b.embedded_distance < -0.5f && a.embedded_distance > -0.5f) {
      return false;
    }

    if (setup == SeamPosition::spRear && a.position.y() != b.position.y()) {
      return a.position.y() > b.position.y();
    }

    float distance_penalty_a = 0.0f;
    float distance_penalty_b = 0.0f;
    if (setup == spNearest) {
      distance_penalty_a = 1.0f - gauss((a.position.head<2>() - preffered_location).norm(), 0.0f, 1.0f, 0.005f);
      distance_penalty_b = 1.0f - gauss((b.position.head<2>() - preffered_location).norm(), 0.0f, 1.0f, 0.005f);
    }

    float penalty_a = a.overhang + a.visibility +
                      angle_importance * compute_angle_penalty(a.local_ccw_angle)
                      + distance_penalty_a;
    float penalty_b = b.overhang + b.visibility +
                      angle_importance * compute_angle_penalty(b.local_ccw_angle)
                      + distance_penalty_b;

    return penalty_a < penalty_b;
  }

  bool is_first_not_much_worse(const SeamCandidate &a, const SeamCandidate &b) const {
    if ((setup == SeamPosition::spAligned || setup == SeamPosition::spAlignedBack) && a.central_enforcer != b.central_enforcer) {
      return a.central_enforcer;
    }

    if (a.type == EnforcedBlockedSeamPoint::Enforced) {
      return true;
    }

    if (a.type == EnforcedBlockedSeamPoint::Blocked) {
      return false;
    }

    if (a.type != b.type) {
      return a.type > b.type;
    }

    if ((a.overhang > 0.0f || b.overhang > 0.0f)
        && abs(a.overhang - b.overhang) > (0.1f * a.perimeter.flow_width)) {
      return a.overhang < b.overhang;
    }

    if (a.embedded_distance < -0.5f && b.embedded_distance > -0.5f) {
      return true;
    }
    if (b.embedded_distance < -0.5f && a.embedded_distance > -0.5f) {
      return false;
    }

    if (setup == SeamPosition::spRandom) {
      return true;
    }

    if (setup == SeamPosition::spRear) {
      return a.position.y() + SeamPlacer::seam_align_score_tolerance * 5.0f > b.position.y();
    }

    float penalty_a = a.overhang + a.visibility
                      + angle_importance * compute_angle_penalty(a.local_ccw_angle);
    float penalty_b = b.overhang + b.visibility +
                      angle_importance * compute_angle_penalty(b.local_ccw_angle);

    return penalty_a <= penalty_b || penalty_a - penalty_b < SeamPlacer::seam_align_score_tolerance;
  }

  bool are_similar(const SeamCandidate &a, const SeamCandidate &b) const {
    return is_first_not_much_worse(a, b) && is_first_not_much_worse(b, a);
  }
};

#ifdef DEBUG_FILES
void debug_export_points(const std::vector<PrintObjectSeamData::LayerSeams> &layers,
                         const BoundingBox &bounding_box, const SeamComparator &comparator) {
  for (size_t layer_idx = 0; layer_idx < layers.size(); ++layer_idx) {
    std::string angles_file_name = debug_out_path(
        ("angles_" + std::to_string(layer_idx) + ".svg").c_str());
    SVG angles_svg { angles_file_name, bounding_box };
    float min_vis = 0;
    float max_vis = min_vis;

    float min_weight = std::numeric_limits<float>::min();
    float max_weight = min_weight;

    for (const SeamCandidate &point : layers[layer_idx].points) {
      Vec3i32 color = value_to_rgbi(-PI, PI, point.local_ccw_angle);
      std::string fill = "rgb(" + std::to_string(color.x()) + "," + std::to_string(color.y()) + ","
                         + std::to_string(color.z()) + ")";
      angles_svg.draw(scaled(Vec2f(point.position.head<2>())), fill);
      min_vis = std::min(min_vis, point.visibility);
      max_vis = std::max(max_vis, point.visibility);

      min_weight = std::min(min_weight, -compute_angle_penalty(point.local_ccw_angle));
      max_weight = std::max(max_weight, -compute_angle_penalty(point.local_ccw_angle));

    }

    std::string visiblity_file_name = debug_out_path(
        ("visibility_" + std::to_string(layer_idx) + ".svg").c_str());
    SVG visibility_svg { visiblity_file_name, bounding_box };
    std::string weights_file_name = debug_out_path(
        ("weight_" + std::to_string(layer_idx) + ".svg").c_str());
    SVG weight_svg { weights_file_name, bounding_box };
    std::string overhangs_file_name = debug_out_path(
        ("overhang_" + std::to_string(layer_idx) + ".svg").c_str());
    SVG overhangs_svg { overhangs_file_name, bounding_box };

    for (const SeamCandidate &point : layers[layer_idx].points) {
      Vec3i32 color = value_to_rgbi(min_vis, max_vis, point.visibility);
      std::string visibility_fill = "rgb(" + std::to_string(color.x()) + "," + std::to_string(color.y()) + ","
                                    + std::to_string(color.z()) + ")";
      visibility_svg.draw(scaled(Vec2f(point.position.head<2>())), visibility_fill);

      Vec3i32 weight_color = value_to_rgbi(min_weight, max_weight,
                                         -compute_angle_penalty(point.local_ccw_angle));
      std::string weight_fill = "rgb(" + std::to_string(weight_color.x()) + "," + std::to_string(weight_color.y())
                                + ","
                                + std::to_string(weight_color.z()) + ")";
      weight_svg.draw(scaled(Vec2f(point.position.head<2>())), weight_fill);

      Vec3i32 overhang_color = value_to_rgbi(-0.5, 0.5, std::clamp(point.overhang, -0.5f, 0.5f));
      std::string overhang_fill = "rgb(" + std::to_string(overhang_color.x()) + ","
                                  + std::to_string(overhang_color.y())
                                  + ","
                                  + std::to_string(overhang_color.z()) + ")";
      overhangs_svg.draw(scaled(Vec2f(point.position.head<2>())), overhang_fill);
    }
  }
}
#endif

void pick_seam_point(std::vector<SeamCandidate> &perimeter_points, size_t start_index,
                     const SeamComparator &comparator) {
  size_t end_index = perimeter_points[start_index].perimeter.end_index;

  size_t seam_index = start_index;
  for (size_t index = start_index; index < end_index; ++index) {
    if (comparator.is_first_better(perimeter_points[index], perimeter_points[seam_index])) {
      seam_index = index;
    }
  }
  perimeter_points[start_index].perimeter.seam_index = seam_index;
}

size_t pick_nearest_seam_point_index(const std::vector<SeamCandidate> &perimeter_points, size_t start_index,
                                     const Vec2f &preffered_location) {
  size_t end_index = perimeter_points[start_index].perimeter.end_index;
  SeamComparator comparator { spNearest };

  size_t seam_index = start_index;
  for (size_t index = start_index; index < end_index; ++index) {
    if (comparator.is_first_better(perimeter_points[index], perimeter_points[seam_index], preffered_location)) {
      seam_index = index;
    }
  }
  return seam_index;
}

void pick_random_seam_point(const std::vector<SeamCandidate> &perimeter_points, size_t start_index) {
  SeamComparator comparator { spRandom };

  size_t viable_example_index = start_index;
  size_t end_index = perimeter_points[start_index].perimeter.end_index;
  struct Viable {
    size_t index;
    float edge_length;
    Vec3f edge;
  };
  std::vector<Viable> viables;

  const Vec3f pseudornd_seed = perimeter_points[viable_example_index].position;
  float rand = std::abs(sin(pseudornd_seed.dot(Vec3f(12.9898f,78.233f, 133.3333f))) * 43758.5453f);
  rand = rand - (int) rand;

  const auto free_length = [&](size_t index, const Vec3f &edge) {
    const SeamCandidate &next = perimeter_points[index == end_index - 1 ? start_index : index + 1];
    return next.type == EnforcedBlockedSeamPoint::Blocked && perimeter_points[index].type != EnforcedBlockedSeamPoint::Blocked ? 0.f : edge.norm();
  };

  for (size_t index = start_index; index < end_index; ++index) {
    if (comparator.are_similar(perimeter_points[index], perimeter_points[viable_example_index])) {
      Vec3f edge_to_next { perimeter_points[index == end_index - 1 ? start_index : index + 1].position
                         - perimeter_points[index].position };
      float dist_to_next = free_length(index, edge_to_next);
      viables.push_back( { index, dist_to_next, edge_to_next });
    } else if (comparator.is_first_not_much_worse(perimeter_points[viable_example_index],
                                                  perimeter_points[index])) {
    } else {
      viable_example_index = index;
      viables.clear();

      Vec3f edge_to_next = (perimeter_points[index == end_index - 1 ? start_index : index + 1].position
                            - perimeter_points[index].position);
      float dist_to_next = free_length(index, edge_to_next);
      viables.push_back( { index, dist_to_next, edge_to_next });
    }
  }

  float len_sum = std::accumulate(viables.begin(), viables.end(), 0.0f, [](const float acc, const Viable &v) {
    return acc + v.edge_length;
  });
  float picked_len = len_sum * rand;

  size_t point_idx = 0;
  while (picked_len - viables[point_idx].edge_length > 0) {
    picked_len = picked_len - viables[point_idx].edge_length;
    point_idx++;
  }

  Perimeter &perimeter = perimeter_points[start_index].perimeter;
  perimeter.seam_index = viables[point_idx].index;
  perimeter.final_seam_position = perimeter_points[perimeter.seam_index].position
                                  + viables[point_idx].edge.normalized() * picked_len;
  perimeter.finalized = true;
}

}
static SeamPosition seam_order(const PrintObject &object) {
  const SeamPosition position = object.config().seam_position.value;
  return position == spStrongest ? spAligned : position;
}

static bool faces_wall_across_gap(const SeamPlacerImpl::SeamOutline &outline, const Vec2d &point, double half_width, double inset) {
  boost::container::small_vector<Vec2d, 4> own, opposite;
  return outline.faces_wall(point, half_width, inset, [&](const Linef &line, double squared) {
    const Vec2d along = (line.b - line.a).normalized();
    const double front = cross2(point - line.a, along);
    const bool on_wall = front <= 0. && std::sqrt(squared) <= 1.5 * half_width + inset;
    if (!on_wall && front <= half_width + inset + 0.05)
      return false;
    const auto &others = on_wall ? opposite : own;
    for (const Vec2d &other : others)
      if (along.dot(other) < -0.85)
        return true;
    (on_wall ? own : opposite).push_back(along);
    return false;
  });
}

static bool split_beside_gaps(Polygon &polygon, const SeamPlacerImpl::SeamOutline &outline, double half_width, double inset, bool corners_only) {
  const auto in_gap = [&](const Point &point) { return faces_wall_across_gap(outline, unscaled(point), half_width, inset); };
  if (corners_only && std::none_of(polygon.points.begin(), polygon.points.end(), in_gap))
    return false;
  Points points;
  for (const Line &line : polygon.lines()) {
    const int parts = std::max(1, int(unscale<double>(line.length())));
    for (int k = 0; k < parts; ++k)
      points.emplace_back(lerp(line.a, line.b, double(k) / parts));
  }
  const size_t beside = std::count_if(points.begin(), points.end(), in_gap);
  if (beside == 0 || beside == points.size())
    return false;
  polygon.points = std::move(points);
  return true;
}

static void block_points_in_gaps(SeamPlacerImpl::Perimeter &perimeter, std::vector<SeamPlacerImpl::SeamCandidate> &points,
                                 const SeamPlacerImpl::SeamOutline &outline, double half_width, double inset) {
  using namespace SeamPlacerImpl;
  std::vector<size_t> in_gap;
  size_t open = 0;
  for (size_t i = perimeter.start_index; i < perimeter.end_index; ++i) {
    if (points[i].type == EnforcedBlockedSeamPoint::Blocked)
      continue;
    if (points[i].type == EnforcedBlockedSeamPoint::Neutral &&
        faces_wall_across_gap(outline, points[i].position.head<2>().cast<double>(), half_width, inset))
      in_gap.push_back(i);
    else
      ++open;
  }
  if (open > 0)
    for (size_t i : in_gap)
      points[i].type = EnforcedBlockedSeamPoint::Blocked;
}

void SeamPlacer::gather_seam_candidates(const PrintObject *po, const SeamPlacerImpl::GlobalModelInfo &global_model_info,
                                        PreciseSeam::PreciseSeamWarnings* warnings) {
  using namespace SeamPlacerImpl;
  PrintObjectSeamData &seam_data = m_seam_per_object.at(po);
  seam_data.layers.resize(po->layer_count());

  tbb::parallel_for(tbb::blocked_range<size_t>(0, po->layers().size()),
                    [po, &global_model_info, &seam_data, warnings]
                    (tbb::blocked_range<size_t> r) {
                      for (size_t layer_idx = r.begin(); layer_idx < r.end(); ++layer_idx) {
                        PrintObjectSeamData::LayerSeams &layer_seams = seam_data.layers[layer_idx];
                        const Layer *layer = po->get_layer(layer_idx);
                        const LoadedLayer loaded(*layer, Layer::Walls), outlines(*layer, Layer::Slices);
                        auto unscaled_z = layer->slice_z;
                        std::vector<const LayerRegion*> regions;
                        const bool has_precise_seam_modifiers = !global_model_info.precise_seam_strong_volumes.empty() ||
                                                               !global_model_info.precise_seam_weak_volumes.empty();
                        Polygons polygons = extract_perimeter_polygons(layer, regions, has_precise_seam_modifiers);
                        layer_seams.points.reserve(count_points(polygons));
                        const SeamOutline outline(to_unscaled_linesf(layer->lslices));
                        const bool corners_only = po->config().seam_position.value != spStrongest && po->config().seam_position.value != spRandom;
                        const int inset_layers = po->config().elefant_foot_compensation_layers.value;
                        const double inset = po->config().raft_layers.value == 0 && int(layer_idx) < inset_layers ?
                            po->config().elefant_foot_compensation.value * (1. - double(layer_idx) / inset_layers) : 0.;
                        for (size_t poly_index = 0; poly_index < polygons.size(); ++poly_index) {
                          const double half_width = regions[poly_index] != nullptr ? 0.5 * regions[poly_index]->flow(FlowRole::frExternalPerimeter).width() : 0.;
                          const bool beside_gap = half_width > 0. && split_beside_gaps(polygons[poly_index], outline, half_width, inset, corners_only);
                          process_perimeter_polygon(polygons[poly_index], unscaled_z,
                                                    regions[poly_index], global_model_info, layer_seams,
                                                    warnings);
                          if (beside_gap)
                            block_points_in_gaps(layer_seams.perimeters.back(), layer_seams.points, outline, half_width, inset);
                        }
                        auto functor = SeamCandidateCoordinateFunctor { layer_seams.points };
                        seam_data.layers[layer_idx].points_tree =
                            std::make_unique<PrintObjectSeamData::SeamCandidatesTree>(functor,
                                                                                      layer_seams.points.size());
                      }
                    }
  );
}

void SeamPlacer::calculate_candidates_visibility(const PrintObject *po,
                                                 const SeamPlacerImpl::GlobalModelInfo &global_model_info) {

  std::vector<PrintObjectSeamData::LayerSeams> &layers = m_seam_per_object.at(po).layers;
  tbb::enumerable_thread_specific<SeamPlacerImpl::GlobalModelInfo::NearbySamples> nearby_samples;
  tbb::parallel_for(tbb::blocked_range<size_t>(0, layers.size()),
                    [&layers, &global_model_info, &nearby_samples](tbb::blocked_range<size_t> r) {
                      SeamPlacerImpl::GlobalModelInfo::NearbySamples &nearby = nearby_samples.local();
                      for (size_t layer_idx = r.begin(); layer_idx < r.end(); ++layer_idx)
                        for (auto &perimeter_point : layers[layer_idx].points)
                          perimeter_point.visibility = global_model_info.calculate_point_visibility(perimeter_point.position, nearby);
                    });
}

void SeamPlacer::calculate_overhangs_and_layer_embedding(const PrintObject *po) {
  using namespace SeamPlacerImpl;
  struct PerimeterDistancer {
    OutlineDistancer<Linef> outline;
    std::optional<SeamDistancer> bands;

    PerimeterDistancer(Linesf &&lines, bool strong) {
      if (AABBTreeLines::PackedOutline::enabled()) {
        if (strong)
          outline = OutlineDistancer<Linef>(Linesf(lines));
        bands.emplace(std::move(lines));
      } else
        outline = OutlineDistancer<Linef>(std::move(lines));
    }

    double distance(const Vec2d &point, size_t &hint) const {
      return bands ? bands->distance(point) : outline.distance<true>(point, hint);
    }
  };

  std::vector<PrintObjectSeamData::LayerSeams> &layers = m_seam_per_object.at(po).layers;
  const bool strong = po->config().seam_position.value == spStrongest;
  tbb::parallel_for(tbb::blocked_range<size_t>(0, layers.size()),
                    [po, &layers, strong](tbb::blocked_range<size_t> r) {
                      std::unique_ptr<PerimeterDistancer> prev_layer_distancer;
                      if (r.begin() > 0) {
                        const LoadedLayer loaded(*po->layers()[r.begin() - 1], Layer::Slices);
                        prev_layer_distancer = std::make_unique<PerimeterDistancer>(to_unscaled_linesf(po->layers()[r.begin() - 1]->lslices), strong);
                      }

                      for (size_t layer_idx = r.begin(); layer_idx < r.end(); ++layer_idx) {
                        const LoadedLayer loaded(*po->layers()[layer_idx], Layer::Slices);
                        size_t regions_with_perimeter = 0;
                        for (const LayerRegion *region : po->layers()[layer_idx]->regions()) {
                          if (region->has_perimeters()) {
                            regions_with_perimeter++;
                          }
                        };
                        bool should_compute_layer_embedding = regions_with_perimeter > 1;
                        std::unique_ptr<PerimeterDistancer> current_layer_distancer;
                        if (strong || should_compute_layer_embedding || layer_idx + 1 < r.end())
                          current_layer_distancer = std::make_unique<PerimeterDistancer>(to_unscaled_linesf(po->layers()[layer_idx]->lslices), strong);

                        auto& layer_seams = layers[layer_idx];
                        size_t nearest_below = size_t(-1), nearest = size_t(-1);
                        for (SeamCandidate &perimeter_point : layer_seams.points) {
                          Vec2f point = Vec2f { perimeter_point.position.head<2>() };
                          if (prev_layer_distancer.get() != nullptr) {
                            const auto _dist = prev_layer_distancer->distance(point.cast<double>(), nearest_below);
                            perimeter_point.overhang = _dist
                                                       + 0.65f * perimeter_point.perimeter.flow_width
                                                       - tan(SeamPlacer::overhang_angle_threshold)
                                                             * po->layers()[layer_idx]->height;
                            perimeter_point.overhang =
                                perimeter_point.overhang < 0.0f ? 0.0f : perimeter_point.overhang;
                            perimeter_point.unsupported_dist = _dist + 0.4f * perimeter_point.perimeter.flow_width;
                          }

                          if (should_compute_layer_embedding) {
                            perimeter_point.embedded_distance = current_layer_distancer->distance(point.cast<double>(), nearest)
                                                                + 0.65f * perimeter_point.perimeter.flow_width;
                          }
                        }

                        if (strong)
                          add_load_penalty(layer_seams, current_layer_distancer->outline);

                        prev_layer_distancer.swap(current_layer_distancer);
                      }
                    }
  );
}

std::optional<std::pair<size_t, size_t>> SeamPlacer::find_next_seam_in_layer(
    const std::vector<PrintObjectSeamData::LayerSeams> &layers,
    const Vec3f &projected_position,
    const size_t layer_idx, const float max_distance,
    const SeamPlacerImpl::SeamComparator &comparator) const {
  using namespace SeamPlacerImpl;
  std::vector<size_t> nearby_points_indices = nearby_candidates(layers[layer_idx], projected_position, max_distance);

  if (nearby_points_indices.empty()) {
    return {};
  }

  size_t best_nearby_point_index = nearby_points_indices[0];
  size_t nearest_point_index = nearby_points_indices[0];

  for (const size_t &nearby_point_index : nearby_points_indices) {
    const SeamCandidate &point = layers[layer_idx].points[nearby_point_index];
    if (point.perimeter.finalized) {
      continue;
    }
    if (comparator.is_first_better(point, layers[layer_idx].points[best_nearby_point_index],
                                   projected_position.head<2>())
        || layers[layer_idx].points[best_nearby_point_index].perimeter.finalized) {
      best_nearby_point_index = nearby_point_index;
    }
    if ((point.position - projected_position).squaredNorm()
            < (layers[layer_idx].points[nearest_point_index].position - projected_position).squaredNorm()
        || layers[layer_idx].points[nearest_point_index].perimeter.finalized) {
      nearest_point_index = nearby_point_index;
    }
  }

  const SeamCandidate &best_nearby_point = layers[layer_idx].points[best_nearby_point_index];
  const SeamCandidate &nearest_point = layers[layer_idx].points[nearest_point_index];

  if (nearest_point.perimeter.finalized) {
    return {};
  }

  const SeamCandidate &next_layer_seam = layers[layer_idx].points[nearest_point.perimeter.seam_index];

  if (next_layer_seam.central_enforcer
      && (next_layer_seam.position - projected_position).squaredNorm()
             < sqr(3 * max_distance)) {
    return {std::pair<size_t, size_t> {layer_idx, nearest_point.perimeter.seam_index}};
  }

  if (comparator.is_first_not_much_worse(nearest_point, next_layer_seam)) {
    return {std::pair<size_t, size_t> {layer_idx, nearest_point_index}};
  }
  if (comparator.is_first_not_much_worse(best_nearby_point, next_layer_seam)) {
    return {std::pair<size_t, size_t> {layer_idx, best_nearby_point_index}};
  }

  return {};
}

std::vector<std::pair<size_t, size_t>> SeamPlacer::find_seam_string(const PrintObject *po,
                                                                    std::pair<size_t, size_t> start_seam, const SeamPlacerImpl::SeamComparator &comparator) const {
  const std::vector<PrintObjectSeamData::LayerSeams> &layers = m_seam_per_object.find(po)->second.layers;
  int layer_idx = start_seam.first;

  int next_layer = layer_idx + 1;
  int step = 1;
  std::pair<size_t, size_t> prev_point_index = start_seam;
  std::vector<std::pair<size_t, size_t>> seam_string { start_seam };

  auto reverse_lookup_direction = [&]() {
    step = -1;
    prev_point_index = start_seam;
    next_layer = layer_idx - 1;
  };

  while (next_layer >= 0) {
    if (next_layer >= int(layers.size())) {
      reverse_lookup_direction();
      if (next_layer < 0) {
        break;
      }
    }
    float max_distance = SeamPlacer::seam_align_tolerable_dist_factor *
                         layers[start_seam.first].points[start_seam.second].perimeter.flow_width;
    Vec3f prev_position = layers[prev_point_index.first].points[prev_point_index.second].position;
    Vec3f projected_position = prev_position;
    projected_position.z() = float(po->get_layer(next_layer)->slice_z);

    std::optional<std::pair<size_t, size_t>> maybe_next_seam = find_next_seam_in_layer(layers, projected_position,
                                                                                       next_layer,
                                                                                       max_distance, comparator);

    if (maybe_next_seam.has_value()) {
      seam_string.push_back(maybe_next_seam.operator*());
      prev_point_index = seam_string.back();
    } else {
      if (step == 1) {
        reverse_lookup_direction();
        if (next_layer < 0) {
          break;
        }
      } else {
        break;
      }
    }
    next_layer += step;
  }
  return seam_string;
}

void SeamPlacer::align_seam_points(const PrintObject *po, const SeamPlacerImpl::SeamComparator &comparator) {
  using namespace SeamPlacerImpl;

#ifdef DEBUG_FILES
  Slic3r::CNumericLocalesSetter locales_setter;
  auto clusters_f = debug_out_path("seam_clusters.obj");
  FILE *clusters = boost::nowide::fopen(clusters_f.c_str(), "w");
  if (clusters == nullptr) {
    BOOST_LOG_TRIVIAL(error)
        << "stl_write_obj: Couldn't open " << clusters_f << " for writing";
    return;
  }
  auto aligned_f = debug_out_path("aligned_clusters.obj");
  FILE *aligns = boost::nowide::fopen(aligned_f.c_str(), "w");
  if (aligns == nullptr) {
    BOOST_LOG_TRIVIAL(error)
        << "stl_write_obj: Couldn't open " << clusters_f << " for writing";
    return;
  }
#endif

  const std::vector<PrintObjectSeamData::LayerSeams> &layers = m_seam_per_object.at(po).layers;
  std::vector<std::pair<size_t, size_t>> seams;
  for (size_t layer_idx = 0; layer_idx < layers.size(); ++layer_idx) {
    const std::vector<SeamCandidate> &layer_perimeter_points = layers[layer_idx].points;
    size_t current_point_index = 0;
    while (current_point_index < layer_perimeter_points.size()) {
      seams.emplace_back(layer_idx, layer_perimeter_points[current_point_index].perimeter.seam_index);
      current_point_index = layer_perimeter_points[current_point_index].perimeter.end_index;
    }
  }

  std::stable_sort(seams.begin(), seams.end(),
                   [&comparator, &layers](const std::pair<size_t, size_t> &left,
                                          const std::pair<size_t, size_t> &right) {
                     return comparator.is_first_better(layers[left.first].points[left.second],
                                                       layers[right.first].points[right.second]);
                   }
  );

  std::vector<std::pair<size_t, size_t>> seam_string;
  std::vector<std::pair<size_t, size_t>> alternative_seam_string;
  std::vector<Vec2f> observations;
  std::vector<float> observation_points;
  std::vector<float> weights;

  int global_index = 0;
  while (global_index < int(seams.size())) {
    size_t layer_idx = seams[global_index].first;
    size_t seam_index = seams[global_index].second;
    global_index++;
    const std::vector<SeamCandidate> &layer_perimeter_points = layers[layer_idx].points;
    if (layer_perimeter_points[seam_index].perimeter.finalized) {
      continue;
    } else {
      seam_string = this->find_seam_string(po, { layer_idx, seam_index }, comparator);
      size_t step_size = 1 + seam_string.size() / 20;
      for (size_t alternative_start = 0; alternative_start < seam_string.size(); alternative_start += step_size) {
        size_t start_layer_idx = seam_string[alternative_start].first;
        size_t seam_idx =
            layers[start_layer_idx].points[seam_string[alternative_start].second].perimeter.seam_index;
        alternative_seam_string = this->find_seam_string(po,
                                                         std::pair<size_t, size_t>(start_layer_idx, seam_idx), comparator);
        if (alternative_seam_string.size() > seam_string.size()) {
          seam_string = std::move(alternative_seam_string);
        }
      }
      if (seam_string.size() < seam_align_minimum_string_seams) {
        continue;
      }

      std::sort(seam_string.begin(), seam_string.end(),
                [](const std::pair<size_t, size_t> &left, const std::pair<size_t, size_t> &right) {
                  return left.first < right.first;
                });

      global_index--;

      observations.resize(seam_string.size());
      observation_points.resize(seam_string.size());
      weights.resize(seam_string.size());

      auto angle_3d = [](const Vec3f& a, const Vec3f& b){
        return std::abs(acosf(a.normalized().dot(b.normalized())));
      };

      auto angle_weight = [](float angle){
        return 1.0f / (0.1f + compute_angle_penalty(angle));
      };

      float total_length = 0.0f;
      Vec3f last_point_pos = layers[seam_string[0].first].points[seam_string[0].second].position;
      for (size_t index = 0; index < seam_string.size(); ++index) {
        const SeamCandidate &current = layers[seam_string[index].first].points[seam_string[index].second];
        float layer_angle = 0.0f;
        if (index > 0 && index < seam_string.size() - 1) {
          layer_angle = angle_3d(
              current.position
                  - layers[seam_string[index - 1].first].points[seam_string[index - 1].second].position,
              layers[seam_string[index + 1].first].points[seam_string[index + 1].second].position
                  - current.position
          );
        }
        observations[index] = current.position.head<2>();
        observation_points[index] = current.position.z();
        weights[index] = angle_weight(current.local_ccw_angle);
        float curling_influence = layer_angle > 2.0 * std::abs(current.local_ccw_angle) ? -0.8f : 1.0f;
        if (current.type == EnforcedBlockedSeamPoint::Enforced) {
          curling_influence = 1.0f;
          weights[index] += 3.0f;
        }
        total_length += curling_influence * (last_point_pos - current.position).norm();
        last_point_pos = current.position;
      }

      if (comparator.setup == spRear) {
        total_length *= 0.3f;
      }

      size_t number_of_segments = std::max(size_t(1),
                                           size_t(std::max(0.0f,total_length) / SeamPlacer::seam_align_mm_per_segment));
      auto curve = Geometry::fit_cubic_bspline(observations, observation_points, weights, number_of_segments);

      for (size_t index = 0; index < seam_string.size(); ++index) {
        const auto &pair = seam_string[index];
        float t = std::min(1.0f, std::pow(std::abs(layers[pair.first].points[pair.second].local_ccw_angle)
                                              / SeamPlacer::sharp_angle_snapping_threshold, 3.0f));
        if (layers[pair.first].points[pair.second].type == EnforcedBlockedSeamPoint::Enforced){
          t = std::max(0.4f, t);
        }

        Vec3f current_pos = layers[pair.first].points[pair.second].position;
        Vec2f fitted_pos = curve.get_fitted_value(current_pos.z());

        Vec3f final_position = t * current_pos + (1.0f - t) * to_3d(fitted_pos, current_pos.z());

        Perimeter &perimeter = layers[pair.first].points[pair.second].perimeter;
        perimeter.seam_index = pair.second;
        perimeter.final_seam_position = final_position;
        perimeter.finalized = true;
      }

#ifdef DEBUG_FILES
      auto randf = []() {
        return float(rand()) / float(RAND_MAX);
      };
      Vec3f color { randf(), randf(), randf() };
      for (size_t i = 0; i < seam_string.size(); ++i) {
        auto orig_seam = layers[seam_string[i].first].points[seam_string[i].second];
        fprintf(clusters, "v %f %f %f %f %f %f \n", orig_seam.position[0],
                orig_seam.position[1],
                orig_seam.position[2], color[0], color[1],
                color[2]);
      }

      color = Vec3f { randf(), randf(), randf() };
      for (size_t i = 0; i < seam_string.size(); ++i) {
        const Perimeter &perimeter = layers[seam_string[i].first].points[seam_string[i].second].perimeter;
        fprintf(aligns, "v %f %f %f %f %f %f \n", perimeter.final_seam_position[0],
                perimeter.final_seam_position[1],
                perimeter.final_seam_position[2], color[0], color[1],
                color[2]);
      }
#endif
    }
  }

#ifdef DEBUG_FILES
  fclose(clusters);
  fclose(aligns);
#endif

}

namespace SeamPlacerImpl {

size_t occluding_facets(const PrintObject &object) {
  size_t count = 0;
  for (const ModelVolume *volume : object.model_object()->volumes)
    if (volume->is_model_part() || volume->is_negative_volume())
      count += volume->mesh().facets_count();
  return count;
}

bool same_occlusion(const PrintObject &l, const PrintObject &r) {
  const ModelVolumePtrs &l_volumes = l.model_object()->volumes, &r_volumes = r.model_object()->volumes;
  return l.config().seam_position.value == r.config().seam_position.value && l.trafo_sliced().matrix() == r.trafo_sliced().matrix() &&
         std::equal(l_volumes.begin(), l_volumes.end(), r_volumes.begin(), r_volumes.end(), [](const ModelVolume *a, const ModelVolume *b) {
           return a->type() == b->type() && a->mesh_ptr() == b->mesh_ptr() && a->get_matrix().matrix() == b->get_matrix().matrix();
         });
}

template<typename Body>
void for_each_object(const std::vector<const PrintObject*> &objects, const Body &body) {
  const size_t max_facets = !objects.empty() && saves_memory(*objects.front()) ? 0 : 1000000;
  std::vector<std::vector<const PrintObject*>> groups;
  for (const PrintObject *object : objects) {
    auto group = std::find_if(groups.begin(), groups.end(), [object](const auto &other) { return same_occlusion(*other.front(), *object); });
    if (group == groups.end())
      groups.push_back({ object });
    else
      group->push_back(object);
  }
  for (size_t begin = 0; begin < groups.size();) {
    size_t end = begin + 1;
    for (size_t facets = occluding_facets(*groups[begin].front()); end < groups.size(); ++end) {
      facets += occluding_facets(*groups[end].front());
      if (facets > max_facets)
        break;
    }
    tbb::parallel_for(begin, end, [&groups, &body](size_t i) {
      tbb::this_task_arena::isolate([&groups, &body, i]() {
        for (const PrintObject *object : groups[i])
          body(object);
      });
    }, tbb::simple_partitioner());
    begin = end;
  }
}

}

void SeamPlacer::init(const Print &print, std::function<void(void)> throw_if_canceled_func) {
  using namespace SeamPlacerImpl;
  m_seam_per_object.clear();
  m_precise_seam_warning.clear();

  PreciseSeam::PreciseSeamWarnings precise_seam_warnings;

  std::unordered_map<const PrintObject*, std::unique_ptr<GlobalModelInfo>> global_model_infos;
  std::vector<const PrintObject*> objects;
  for (const PrintObject *po : print.objects()) {
      throw_if_canceled_func();
      objects.emplace_back(po);
      GlobalModelInfo &global_model_info = *(global_model_infos[po] = std::make_unique<GlobalModelInfo>());
      gather_enforcers_blockers(global_model_info, po);
      PreciseSeam::init_precise_seam_data(
          global_model_info.precise_seam_strong_volumes,
          global_model_info.precise_seam_weak_volumes,
          m_seam_per_object[po].has_precise_seam_strong_volumes,
          po->model_object());

      for (const ModelVolume* vol : global_model_info.precise_seam_strong_volumes)
          global_model_info.precise_seam_slices[vol] = PreciseSeam::prepare_modifier_slices(po->slice_single_volume_regions(vol));
      for (const ModelVolume* vol : global_model_info.precise_seam_weak_volumes)
          global_model_info.precise_seam_slices[vol] = PreciseSeam::prepare_modifier_slices(po->slice_single_volume_regions(vol));
      for (const ModelVolume* vol : global_model_info.precise_seam_strong_volumes)
          precise_seam_warnings.modifier_usage.try_emplace(vol);
      for (const ModelVolume* vol : global_model_info.precise_seam_weak_volumes)
          precise_seam_warnings.modifier_usage.try_emplace(vol);
  }

  std::unordered_map<const PrintObject*, std::pair<OcclusionKey, bool>> object_keys;
  if (print.releases_layers()) {
    std::vector<const PrintObject*> occluded;
    for (const PrintObject *po : objects) {
      const SeamPosition pos = seam_order(*po);
      if (pos == spAligned || pos == spNearest || pos == spAlignedBack)
        occluded.push_back(po);
    }
    std::vector<OcclusionKey> keys(occluded.size());
    tbb::parallel_for(size_t(0), occluded.size(), [&](size_t i) {
      keys[i] = make_occlusion_key(occluded[i], seam_order(*occluded[i]));
    });
    for (size_t i = 0; i < occluded.size(); ++i) {
      bool unique = true;
      for (size_t j = 0; j < occluded.size(); ++j)
        if (i != j && keys[i] == keys[j]) {
          unique = false;
          break;
        }
      object_keys.emplace(occluded[i], std::make_pair(keys[i], unique));
    }
  }

  for_each_object(objects, [this, &global_model_infos, &precise_seam_warnings, &throw_if_canceled_func, &object_keys](const PrintObject *po) {
    throw_if_canceled_func();
    SeamPosition configured_seam_preference = seam_order(*po);
    SeamComparator comparator { configured_seam_preference };

    {
      std::unique_ptr<GlobalModelInfo> owned_model_info = std::move(global_model_infos.at(po));
      GlobalModelInfo &global_model_info = *owned_model_info;
      if (configured_seam_preference == spAligned || configured_seam_preference == spNearest || configured_seam_preference == spAlignedBack) {
        const auto key_it = object_keys.find(po);
        const OcclusionKey *precomputed_key = key_it == object_keys.end() ? nullptr : &key_it->second.first;
        const bool evict = key_it != object_keys.end() && key_it->second.second;
        const bool store = !evict;
        compute_global_occlusion(global_model_info, po, throw_if_canceled_func, configured_seam_preference, store, evict, precomputed_key);
      }
      throw_if_canceled_func();

      BOOST_LOG_TRIVIAL(debug)
          << "SeamPlacer: gather_seam_candidates: start";
      gather_seam_candidates(po, global_model_info, &precise_seam_warnings);
      BOOST_LOG_TRIVIAL(debug)
          << "SeamPlacer: gather_seam_candidates: end";
      throw_if_canceled_func();
      if (configured_seam_preference == spAligned || configured_seam_preference == spNearest || configured_seam_preference == spAlignedBack) {
        BOOST_LOG_TRIVIAL(debug)
            << "SeamPlacer: calculate_candidates_visibility : start";
        calculate_candidates_visibility(po, global_model_info);
        BOOST_LOG_TRIVIAL(debug)
            << "SeamPlacer: calculate_candidates_visibility : end";
      }
    }
    throw_if_canceled_func();
    BOOST_LOG_TRIVIAL(debug)
        << "SeamPlacer: calculate_overhangs and layer embdedding : start";
    calculate_overhangs_and_layer_embedding(po);
    BOOST_LOG_TRIVIAL(debug)
        << "SeamPlacer: calculate_overhangs and layer embdedding: end";
    throw_if_canceled_func();
    if (configured_seam_preference != spNearest) {
      BOOST_LOG_TRIVIAL(debug)
          << "SeamPlacer: pick_seam_point : start";
      std::vector<PrintObjectSeamData::LayerSeams> &layers = m_seam_per_object.at(po).layers;
      tbb::parallel_for(tbb::blocked_range<size_t>(0, layers.size()),
                        [&layers, configured_seam_preference, comparator](tbb::blocked_range<size_t> r) {
                          for (size_t layer_idx = r.begin(); layer_idx < r.end(); ++layer_idx) {
                            std::vector<SeamCandidate> &layer_perimeter_points = layers[layer_idx].points;
                            for (size_t current = 0; current < layer_perimeter_points.size();
                                 current = layer_perimeter_points[current].perimeter.end_index)
                              if (configured_seam_preference == spRandom)
                                pick_random_seam_point(layer_perimeter_points, current);
                              else
                                pick_seam_point(layer_perimeter_points, current, comparator);
                          }
                        });
      BOOST_LOG_TRIVIAL(debug)
          << "SeamPlacer: pick_seam_point : end";
    }
    throw_if_canceled_func();
    sink_seams_into_threads(*po, m_seam_per_object.at(po).layers);
    throw_if_canceled_func();
    if (configured_seam_preference == spAligned || configured_seam_preference == spRear || configured_seam_preference == spAlignedBack) {
      BOOST_LOG_TRIVIAL(debug)
          << "SeamPlacer: align_seam_points : start";
      align_seam_points(po, comparator);
      BOOST_LOG_TRIVIAL(debug)
          << "SeamPlacer: align_seam_points : end";
    }

    if (m_seam_per_object.at(po).has_precise_seam_strong_volumes) {
      PreciseSeam::restore_precise_seam_positions(m_seam_per_object.at(po).layers);
    }

#ifdef DEBUG_FILES
    debug_export_points(m_seam_per_object.at(po).layers, po->bounding_box(), comparator);
#endif
    if (saves_memory(*po) && configured_seam_preference != spNearest) {
      std::vector<PrintObjectSeamData::LayerSeams> &layers = m_seam_per_object.at(po).layers;
      for (PrintObjectSeamData::LayerSeams &layer_seams : layers) {
        if (layer_seams.points.empty() || layer_seams.perimeters.size() > (size_t(1) << 31))
          continue;
        std::vector<CompactSeamPoint> compact;
        compact.reserve(layer_seams.points.size());
        bool ok = true;
        for (uint32_t pi = 0; pi < uint32_t(layer_seams.perimeters.size()); ++pi) {
          Perimeter &perim = layer_seams.perimeters[pi];
          if (perim.start_index != compact.size() || perim.end_index < perim.start_index || perim.end_index > layer_seams.points.size()) {
            ok = false;
            break;
          }
          if (perim.end_index > perim.start_index) {
            if (perim.seam_index < perim.start_index || perim.seam_index >= perim.end_index) {
              ok = false;
              break;
            }
            const SeamCandidate &sc = layer_seams.points[perim.seam_index];
            const size_t idx_prev = perim.seam_index == perim.start_index ? perim.end_index - 1 : perim.seam_index - 1;
            const size_t idx_next = perim.seam_index == perim.end_index - 1 ? perim.start_index : perim.seam_index + 1;
            perim.seam_candidate_pos = sc.position;
            perim.seam_prev_pos = layer_seams.points[idx_prev].position;
            perim.seam_next_pos = layer_seams.points[idx_next].position;
            perim.seam_unsupported_dist = sc.unsupported_dist;
            perim.seam_local_ccw_angle = sc.local_ccw_angle;
            perim.seam_enforced = sc.type == EnforcedBlockedSeamPoint::Enforced;
          }
          for (size_t k = perim.start_index; k < perim.end_index; ++k)
            compact.push_back({ layer_seams.points[k].position, pi, layer_seams.points[k].type == EnforcedBlockedSeamPoint::Blocked });
        }
        if (ok && compact.size() == layer_seams.points.size()) {
          layer_seams.compact_points = std::move(compact);
          if (layer_seams.points_tree) {
            layer_seams.points_tree->coordinate.compact_points = layer_seams.compact_points.data();
            layer_seams.points_tree->coordinate.seam_candidates = nullptr;
          }
          std::vector<SeamCandidate>().swap(layer_seams.points);
        }
      }
    }
  });

  {
      const unsigned failed_types = precise_seam_warnings.failed_types.load(std::memory_order_relaxed);
      const unsigned mi = precise_seam_warnings.multiple_intersections.load(std::memory_order_relaxed);
      const unsigned fc = precise_seam_warnings.full_containment.load(std::memory_order_relaxed);
      const size_t failed = precise_seam_warnings.failed_fragments.load(std::memory_order_relaxed);
      if (failed > PreciseSeam::failed_fragment_log_limit)
          BOOST_LOG_TRIVIAL(warning) << "[PreciseSeamIntersectionFailed] " << failed
              << " fragments discarded; first " << PreciseSeam::failed_fragment_log_limit
              << " logged (parallel processing order), " << (failed - PreciseSeam::failed_fragment_log_limit)
              << " omitted";
      const size_t recovered = precise_seam_warnings.recovered_fragments.load(std::memory_order_relaxed);
      if (recovered > PreciseSeam::failed_fragment_log_limit)
          BOOST_LOG_TRIVIAL(warning) << "[PreciseSeamFragmentRecovered] " << recovered
              << " fragments recovered; first " << PreciseSeam::failed_fragment_log_limit
              << " logged (parallel processing order), " << (recovered - PreciseSeam::failed_fragment_log_limit)
              << " omitted";
      const auto type_list = [](unsigned mask) {
          const std::pair<ModelVolumeType, std::string> types[] = {
              {ModelVolumeType::PRECISE_SEAM_CENTER, _u8L("Seam Center")},
              {ModelVolumeType::PRECISE_SEAM_LEFT, _u8L("Seam Left")},
              {ModelVolumeType::PRECISE_SEAM_RIGHT, _u8L("Seam Right")},
              {ModelVolumeType::PRECISE_SEAM_ENFORCED, _u8L("Seam Enforced")},
              {ModelVolumeType::PRECISE_SEAM_BLOCKED, _u8L("Seam Blocked")},
              {ModelVolumeType::PRECISE_SEAM_NEUTRAL, _u8L("Seam Neutral")}};
          std::string list;
          for (const auto &[type, name] : types)
              if (mask & PreciseSeam::PreciseSeamWarnings::type_bit(type))
                  list += (list.empty() ? "" : ", ") + name;
          return list;
      };
      std::vector<std::string> parts;
      if (failed_types != 0)
          parts.push_back((boost::format(_u8L("failed to process some intersections (%1%)")) % type_list(failed_types)).str());
      if (mi != 0)
          parts.push_back((boost::format(_u8L("multiple intersections with a perimeter, only one was used (%1%)")) % type_list(mi)).str());
      if (fc != 0)
          parts.push_back((boost::format(_u8L("a perimeter is fully inside a modifier, the modifier was not applied to it (%1%)")) % type_list(fc)).str());
      std::vector<const ModelVolume*> no_effect;
      for (const PrintObject *po : print.objects())
          for (const ModelVolume *volume : po->model_object()->volumes) {
              const auto it = precise_seam_warnings.modifier_usage.find(volume);
              if (it != precise_seam_warnings.modifier_usage.end() &&
                  it->second.checked.load(std::memory_order_relaxed) &&
                  !it->second.reached.load(std::memory_order_relaxed) &&
                  std::find(no_effect.begin(), no_effect.end(), volume) == no_effect.end())
                  no_effect.push_back(volume);
          }
      for (const ModelVolume *volume : no_effect)
          BOOST_LOG_TRIVIAL(warning) << "[PreciseSeamNoEffect] object=\"" << volume->get_object()->name
              << "\" modifier=\"" << volume->name << "\"";
      if (!no_effect.empty()) {
          const ModelVolume *first = no_effect.front();
          if (no_effect.size() == 1)
              parts.push_back((boost::format(_u8L("modifier \"%1%\" of \"%2%\" had no effect on the seam (it might not reach the centerline of the printed perimeter)"))
                  % first->name % first->get_object()->name).str());
          else
              parts.push_back((boost::format(_u8L("modifier \"%1%\" of \"%2%\" (%3% in total) had no effect on the seam (it might not reach the centerline of the printed perimeter)"))
                  % first->name % first->get_object()->name % no_effect.size()).str());
      }
      if (!parts.empty()) {
          std::string warning_text = _u8L("Precise Seam") + ": ";
          for (size_t i = 0; i < parts.size(); ++i) {
              if (i > 0) warning_text += "; ";
              warning_text += parts[i];
          }
          warning_text += ". ";
          warning_text += _u8L("Seam placement may differ from expected.");
          m_precise_seam_warning = std::move(warning_text);
      }
  }
}

void SeamPlacer::release_printed(const Layer &layer) {
  const auto seams = m_seam_per_object.find(layer.object());
  const size_t raft_layers = layer.object()->slicing_parameters().raft_layers();
  if (seams == m_seam_per_object.end() || layer.id() < raft_layers || layer.id() - raft_layers >= seams->second.layers.size())
    return;
  seams->second.layers[layer.id() - raft_layers] = {};
}

static std::optional<Point> turning_seam_around_hole(const Layer &layer, const ExtrusionLoop &loop) {
  const auto circle_of = [](const Polygon &outline) -> std::optional<Vec3d> {
    const double area = std::abs(outline.area()), length = outline.length();
    if (4. * PI * area < 0.9 * length * length)
      return {};
    const Vec2d center = outline.centroid().cast<double>();
    return Vec3d(center.x(), center.y(), std::sqrt(area / PI));
  };
  const auto around = [](const Vec3d &a, const Vec3d &b) { return (a - b).head<2>().norm() < scale_(0.3); };
  const std::optional<Vec3d> ring = circle_of(loop.polygon());
  if (!ring || ring->z() > scale_(24.))
    return {};
  const Point center(coord_t(ring->x()), coord_t(ring->y()));
  for (size_t i = 0; i < layer.lslices.size(); ++i) {
    if (!layer.lslices_bboxes[i].contains(center))
      continue;
    for (const Polygon &opening : layer.lslices[i].holes) {
      const std::optional<Vec3d> hole = circle_of(opening);
      if (!hole || !around(*hole, *ring) || hole->z() < scale_(0.75) || hole->z() > scale_(6.))
        continue;
      const std::optional<Vec3d> boss = circle_of(layer.lslices[i].contour);
      const bool on_outside = boss && around(*boss, *ring) && boss->z() - ring->z() < ring->z() - hole->z();
      if (on_outside && (loop.role() == erExternalPerimeter || boss->z() > 4. * hole->z()))
        return {};
      const double angle = 2.39996 * layer.id();
      return Point(coord_t(ring->x() + ring->z() * std::cos(angle)), coord_t(ring->y() + ring->z() * std::sin(angle)));
    }
  }
  return {};
}

void SeamPlacer::place_seam(const Layer *layer, ExtrusionLoop &loop,
                            const Point &last_pos, float& overhang) const {
  using namespace SeamPlacerImpl;
  const PrintObject *po = layer->object();
  assert(dynamic_cast<const SupportLayer*>(layer) == nullptr);
  assert(layer->id() >= po->slicing_parameters().raft_layers());
  const size_t layer_index = layer->id() - po->slicing_parameters().raft_layers();
  const double unscaled_z = layer->slice_z;

  auto get_next_loop_point = [&loop](ExtrusionLoop::ClosestPathPoint current) {
    current.segment_idx += 1;
    if (current.segment_idx >= loop.paths[current.path_idx].polyline.points.size()) {
      current.path_idx = next_idx_modulo(current.path_idx, loop.paths.size());
      current.segment_idx = 0;
    }
    current.foot_pt = loop.paths[current.path_idx].polyline.points[current.segment_idx].to_point();
    return current;
  };

  const PrintObjectSeamData::LayerSeams &layer_perimeters =
      m_seam_per_object.find(layer->object())->second.layers[layer_index];
  const bool use_compact = !layer_perimeters.compact_points.empty();

  size_t closest_perimeter_point_index = 0;
  const Perimeter *matched_perimeter = nullptr;
  {
    const Perimeter *closest_perimeter = nullptr;
    ExtrusionLoop::ClosestPathPoint closest_point{0, 0, loop.paths[0].polyline.points[0].to_point()};
    size_t points_count = std::accumulate(loop.paths.begin(), loop.paths.end(), 0, [](size_t acc,const ExtrusionPath& p) {
      return acc + p.polyline.points.size();
    });
    for (size_t i = 0; i < points_count; ++i) {
      Vec2f unscaled_p = unscaled<float>(closest_point.foot_pt);
      closest_perimeter_point_index = closest_candidate(layer_perimeters, to_3d(unscaled_p, float(unscaled_z)));
      const Perimeter *cand_perimeter = use_compact
          ? &layer_perimeters.perimeters[layer_perimeters.compact_points[closest_perimeter_point_index].perimeter_idx]
          : &layer_perimeters.points[closest_perimeter_point_index].perimeter;
      if (closest_perimeter != cand_perimeter) {
        closest_perimeter = cand_perimeter;
        closest_point = get_next_loop_point(closest_point);
      } else {
        break;
      }
    }
    matched_perimeter = closest_perimeter;
  }

  const Perimeter &perimeter = matched_perimeter != nullptr
      ? *matched_perimeter
      : (use_compact
            ? layer_perimeters.perimeters[layer_perimeters.compact_points[closest_perimeter_point_index].perimeter_idx]
            : layer_perimeters.points[closest_perimeter_point_index].perimeter);

  Vec3f seam_position;
  Vec3f candidate_pos;
  Vec3f prev_pos;
  Vec3f next_pos;
  float local_ccw_angle = 0.f;
  bool enforced = false;
  if (use_compact) {
    enforced = perimeter.seam_enforced;
    seam_position = perimeter.finalized ? perimeter.final_seam_position : perimeter.seam_candidate_pos;
    overhang = perimeter.seam_unsupported_dist;
    candidate_pos = perimeter.seam_candidate_pos;
    prev_pos = perimeter.seam_prev_pos;
    next_pos = perimeter.seam_next_pos;
    local_ccw_angle = perimeter.seam_local_ccw_angle;
  } else {
    size_t seam_index;
    if (perimeter.finalized) {
      seam_position = perimeter.final_seam_position;
      seam_index = perimeter.seam_index;
    } else {
      seam_index =
          po->config().seam_position == spNearest ?
                                                  pick_nearest_seam_point_index(layer_perimeters.points, perimeter.start_index,
                                                                                unscaled<float>(last_pos)) :
                                                  perimeter.seam_index;
      seam_position = layer_perimeters.points[seam_index].position;
    }
    const SeamCandidate &perimeter_point = layer_perimeters.points[seam_index];
    enforced = perimeter_point.type == EnforcedBlockedSeamPoint::Enforced;
    overhang = perimeter_point.unsupported_dist;
    candidate_pos = perimeter_point.position;
    local_ccw_angle = perimeter_point.local_ccw_angle;
    size_t index_of_prev =
        seam_index == perimeter_point.perimeter.start_index ?
                                                            perimeter_point.perimeter.end_index - 1 :
                                                            seam_index - 1;
    size_t index_of_next =
        seam_index == perimeter_point.perimeter.end_index - 1 ?
                                                              perimeter_point.perimeter.start_index :
                                                              seam_index + 1;
    prev_pos = layer_perimeters.points[index_of_prev].position;
    next_pos = layer_perimeters.points[index_of_next].position;
  }

  Point seam_point = Point::new_scale(seam_position.x(), seam_position.y());

  if (loop.role() == ExtrusionRole::erPerimeter) {
    ExtrusionLoop::ClosestPathPoint projected_point = loop.get_closest_path_and_point(seam_point, false);
    float depth = (float) unscale(Point(seam_point - projected_point.foot_pt)).norm();
    float beta_angle = cos(local_ccw_angle / 2.0f);

    if ((seam_position - candidate_pos).squaredNorm() < depth &&
        local_ccw_angle < -EPSILON
    ) {
      Vec2f dir_to_middle =
          ((candidate_pos - prev_pos).head<2>().normalized()
           + (candidate_pos - next_pos).head<2>().normalized())
          * 0.5;
      depth = 1.4142 * depth / beta_angle;
      Vec2f final_pos = candidate_pos.head<2>() + depth * dir_to_middle;
      projected_point = loop.get_closest_path_and_point(Point::new_scale(final_pos.x(), final_pos.y()), false);
    } else {
      depth = depth * beta_angle / 1.4142;
    }

    seam_point = projected_point.foot_pt;

    if (po->config().staggered_inner_seams && loop.length() > 0.0) {
      depth = std::max(loop.paths[projected_point.path_idx].width, depth);

      while (depth > 0.0f) {
        auto next_point = get_next_loop_point(projected_point);
        Vec2f a = unscale(projected_point.foot_pt).cast<float>();
        Vec2f b = unscale(next_point.foot_pt).cast<float>();
        float dist = (a - b).norm();
        if (dist > depth) {
          Vec2f final_pos = a + (b - a) * depth / dist;
          next_point.foot_pt = Point::new_scale(final_pos.x(), final_pos.y());
        }
        depth -= dist;
        projected_point = next_point;
      }
      seam_point = projected_point.foot_pt;
    }
  }

  const bool reinforced = std::any_of(layer->regions().begin(), layer->regions().end(), [](const LayerRegion *region) { return region->region().config().reinforce_holes.value; });
  const bool in_thread = loop.role() == erExternalPerimeter && perimeter.in_thread;
  if (reinforced && !in_thread && !enforced)
    if (const std::optional<Point> turned = turning_seam_around_hole(*layer, loop)) {
      const Point  beside  = loop.get_closest_path_and_point(*turned, false).foot_pt;
      const size_t closest = closest_candidate(layer_perimeters, to_3d(unscaled<float>(beside), float(unscaled_z)));
      const bool   blocked = use_compact ? bool(layer_perimeters.compact_points[closest].blocked) :
                                           layer_perimeters.points[closest].type == EnforcedBlockedSeamPoint::Blocked;
      if (!blocked)
        seam_point = beside;
    }

  if (!loop.split_at_vertex(seam_point, scaled<double>(0.0015))) {
    loop.split_at(seam_point, true);
  }

}

void clear_seam_occlusion() {
  std::lock_guard<std::mutex> lock(SeamPlacerImpl::occlusion_mutex);
  SeamPlacerImpl::occlusion_cache.clear();
}

std::future<void> prepare_seam_occlusion(const Print &print, std::function<void(void)> throw_if_canceled) {
  if (print.memory_use() == Print::MemoryUse::Low)
    return {};
  constexpr size_t PreparedFacets = 1000000;
  std::vector<const PrintObject *> objects;
  for (const PrintObject *po : print.objects())
    if (const SeamPosition position = seam_order(*po);
        !po->get_shared_object() && objects.size() < SeamPlacerImpl::occlusion_cache_capacity &&
        (position == spAligned || position == spNearest || position == spAlignedBack) && SeamPlacerImpl::occluding_facets(*po) <= PreparedFacets)
      objects.emplace_back(po);
  return std::async(std::launch::async, [objects = std::move(objects), throw_if_canceled = std::move(throw_if_canceled)]() {
    tbb::task_arena arena(tbb::task_arena::automatic, 1, tbb::task_arena::priority::low);
    arena.execute([&objects, &throw_if_canceled]() {
      try {
        SeamPlacerImpl::for_each_object(objects, [&throw_if_canceled](const PrintObject *po) {
          SeamPlacerImpl::GlobalModelInfo unused;
          SeamPlacerImpl::compute_global_occlusion(unused, po, throw_if_canceled, seam_order(*po));
        });
      } catch (...) {
      }
    });
  });
}

}
