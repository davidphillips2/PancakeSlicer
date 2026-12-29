/*******************************************************************************
* Author    :  Angus Johnson                                                   *
* Date      :  5 November 2025                                                 *
* Website   :  https://www.angusj.com                                          *
* Copyright :  Angus Johnson 2010-2025                                         *
* Purpose   :  This is the main polygon clipping module                        *
* License   :  https://www.boost.org/LICENSE_1_0.txt                           *
*******************************************************************************/

#include "clipper2/clipper.engine.h"
#include "clipper2/clipper.h"
#include <stdexcept>
#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <new>
#include <oneapi/tbb/scalable_allocator.h>
#include "clipper.wide.h"

// https://github.com/AngusJohnson/Clipper2/discussions/334
// #discussioncomment-4248602
#if defined(_MSC_VER) && ( defined(_M_AMD64) || defined(_M_X64) )
#include <xmmintrin.h>
#include <emmintrin.h>
#define fmin(a,b) _mm_cvtsd_f64(_mm_min_sd(_mm_set_sd(a),_mm_set_sd(b)))
#define fmax(a,b) _mm_cvtsd_f64(_mm_max_sd(_mm_set_sd(a),_mm_set_sd(b)))
#define nearbyint(a) _mm_cvtsd_si64(_mm_set_sd(a)) /* Note: expression type is (int64_t) */
#endif

#ifdef USINGZ
namespace Clipper2Lib_Z {
#else
namespace Clipper2Lib {
#endif

  // Orca: tbbmalloc scales far better than the default heap when all slicing threads clip at once.
  static void* NodeAlloc(size_t size)
  {
    if (void* p = scalable_malloc(size)) return p;
    throw std::bad_alloc();
  }

#define CLIPPER2_DEFINE_NODE_ALLOCATOR(T) \
  void* T::operator new(size_t size) { return NodeAlloc(size); } \
  void T::operator delete(void* ptr) noexcept { scalable_free(ptr); } \
  void* T::operator new[](size_t size) { return NodeAlloc(size); } \
  void T::operator delete[](void* ptr) noexcept { scalable_free(ptr); }
  CLIPPER2_DEFINE_NODE_ALLOCATOR(Vertex)
  CLIPPER2_DEFINE_NODE_ALLOCATOR(OutRec)
  CLIPPER2_DEFINE_NODE_ALLOCATOR(PolyPath)
#undef CLIPPER2_DEFINE_NODE_ALLOCATOR

  void NodeArena::Grow()
  {
    size_t bytes = count_ * node_size_;
    void* chunk = scalable_aligned_malloc(bytes, alignment_);
    if (!chunk) throw std::bad_alloc();
    try { chunks_.push_back(chunk); }
    catch (...) { scalable_aligned_free(chunk); throw; }
    if (chunks_.size() == 1) first_bytes_ = bytes;
    next_ = static_cast<char*>(chunk);
    end_ = next_ + bytes;
    if (count_ < 1024) count_ *= 4;
  }

  void NodeArena::Reuse()
  {
    if (chunks_.empty()) return;
    for (size_t i = 1; i < chunks_.size(); ++i) scalable_aligned_free(chunks_[i]);
    chunks_.resize(1);
    next_ = static_cast<char*>(chunks_[0]);
    end_ = next_ + first_bytes_;
    free_ = nullptr;
    count_ = 256;
  }

  void NodeArena::Reset()
  {
    for (void* chunk : chunks_) scalable_aligned_free(chunk);
    chunks_.clear();
    next_ = end_ = nullptr;
    free_ = nullptr;
    first_bytes_ = 0;
    count_ = 64;
  }

  static const Rect64 invalid_rect = Rect64(false);

  // Every closed path (ie polygon) is made up of a series of vertices forming edge 
  // 'bounds' that alternate between ascending bounds (containing edges going up 
  // relative to the Y-axis) and descending bounds. 'Local Minima' refers to
  // vertices where ascending and descending bounds join at the bottom, and
  // 'Local Maxima' are where ascending and descending bounds join at the top.

  struct Scanline {
    int64_t y = 0;
    Scanline* next = nullptr;

    explicit Scanline(int64_t y_) : y(y_) {}
  };

  struct HorzSegSorter {
    inline bool operator()(const HorzSegment& hs1, const HorzSegment& hs2)
    {
      if (!hs1.right_op || !hs2.right_op) return (hs1.right_op);
      return  hs2.left_op->pt.x > hs1.left_op->pt.x;
    }
  };

  struct KeyedLocalMinima {
    int64_t y, x;
    LocalMinima* minima;
    bool operator<(const KeyedLocalMinima& other) const { return y != other.y ? y > other.y : x < other.x; }
  };

  static void SortLocalMinima(LocalMinimaList& list)
  {
    if (list.size() < 2) return;
    std::vector<KeyedLocalMinima> keyed;
    keyed.reserve(list.size());
    for (LocalMinima* minima : list) keyed.push_back({ minima->vertex->pt.y, minima->vertex->pt.x, minima });
    std::stable_sort(keyed.begin(), keyed.end()); //#594
    for (size_t i = 0; i < keyed.size(); ++i) list[i] = keyed[i].minima;
  }


  inline bool IsOdd(int val)
  {
    return (val & 1) ? true : false;
  }


  inline bool IsHotEdge(const Active& e)
  {
    return (e.outrec);
  }


  inline bool IsOpen(const Active& e)
  {
    return e.is_open;
  }


  inline bool IsOpenEnd(const Vertex& v)
  {
    return (v.flags & (VertexFlags::OpenStart | VertexFlags::OpenEnd)) !=
      VertexFlags::Empty;
  }


  inline bool IsOpenEnd(const Active& ae)
  {
    return IsOpenEnd(*ae.vertex_top);
  }


  inline Active* GetPrevHotEdge(const Active& e)
  {
    Active* prev = e.prev_in_ael;
    while (prev && (!IsHotEdge(*prev) || IsOpen(*prev)))
      prev = prev->prev_in_ael;
    return prev;
  }

  inline bool IsFront(const Active& e)
  {
    return (&e == e.outrec->front_edge);
  }

  inline bool IsInvalidPath(OutPt* op)
  {
    return (!op || op->next == op);
  }

  /*******************************************************************************
    *  Dx:                             0(90deg)                                    *
    *                                  |                                           *
    *               +inf (180deg) <--- o ---> -inf (0deg)                          *
    *******************************************************************************/

  inline double GetDx(const Point64& pt1, const Point64& pt2)
  {
    const int64_t dy = pt2.y - pt1.y;
    const int64_t dx = pt2.x - pt1.x;
    if (dy != 0)
      return static_cast<double>(dx) / static_cast<double>(dy);
    else if (dx > 0)
      return -std::numeric_limits<double>::max();
    else
      return std::numeric_limits<double>::max();
  }

  inline int64_t TopX(const Active& ae, const int64_t currentY)
  {
    const int64_t sloped = ae.bot.x + RoundNearest(ae.dx * static_cast<double>(currentY - ae.bot.y));
    const int64_t mask = -static_cast<int64_t>((currentY == ae.top.y) | (ae.top.x == ae.bot.x));
    return (ae.top.x & mask) | (sloped & ~mask);
  }


  inline bool IsHorizontal(const Active& e)
  {
    return (e.top.y == e.bot.y);
  }


  inline bool IsHeadingRightHorz(const Active& e)
  {
    return e.dx == -std::numeric_limits<double>::max();
  }


  inline bool IsHeadingLeftHorz(const Active& e)
  {
    return e.dx == std::numeric_limits<double>::max();
  }


  inline void SwapActives(Active*& e1, Active*& e2)
  {
    Active* e = e1;
    e1 = e2;
    e2 = e;
  }

  inline PathType GetPolyType(const Active& e)
  {
    return e.polytype;
  }

  inline bool IsSamePolyType(const Active& e1, const Active& e2)
  {
    return e1.polytype == e2.polytype;
  }

  inline void SetDx(Active& e)
  {
    e.dx = GetDx(e.bot, e.top);
  }

  inline Vertex* NextVertex(const Active& e)
  {
    if (e.wind_dx > 0)
      return e.vertex_top->next;
    else
      return e.vertex_top->prev;
  }

  //PrevPrevVertex: useful to get the (inverted Y-axis) top of the
  //alternate edge (ie left or right bound) during edge insertion.
  inline Vertex* PrevPrevVertex(const Active& ae)
  {
    if (ae.wind_dx > 0)
      return ae.vertex_top->prev->prev;
    else
      return ae.vertex_top->next->next;
  }

  inline void ClipperBase::CheckJoinLeft(Active& e,
    const Point64& pt, bool check_curr_x)
  {
    const Active* prev = e.prev_in_ael;
    if (prev && IsHotEdge(e) && IsHotEdge(*prev) &&
      (check_curr_x || e.curr_x == prev->curr_x)) JoinLeft(e, pt, check_curr_x);
  }

  inline void ClipperBase::CheckJoinRight(Active& e,
    const Point64& pt, bool check_curr_x)
  {
    const Active* next = e.next_in_ael;
    if (next && IsHotEdge(e) && IsHotEdge(*next) &&
      (check_curr_x || e.curr_x == next->curr_x)) JoinRight(e, pt, check_curr_x);
  }
  inline bool IsMaxima(const Vertex& v)
  {
    return ((v.flags & VertexFlags::LocalMax) != VertexFlags::Empty);
  }


  inline bool IsMaxima(const Active& e)
  {
    return IsMaxima(*e.vertex_top);
  }

  inline Vertex* GetCurrYMaximaVertex_Open(const Active& e)
  {
    Vertex* result = e.vertex_top;
    if (e.wind_dx > 0)
      while ((result->next->pt.y == result->pt.y) &&
        ((result->flags & (VertexFlags::OpenEnd |
          VertexFlags::LocalMax)) == VertexFlags::Empty))
            result = result->next;
    else
      while (result->prev->pt.y == result->pt.y &&
        ((result->flags & (VertexFlags::OpenEnd |
          VertexFlags::LocalMax)) == VertexFlags::Empty))
          result = result->prev;
    if (!IsMaxima(*result)) result = nullptr; // not a maxima
    return result;
  }

    inline Vertex* GetCurrYMaximaVertex(const Active& e)
  {
    Vertex* result = e.vertex_top;
    if (e.wind_dx > 0)
      while (result->next->pt.y == result->pt.y) result = result->next;
    else
      while (result->prev->pt.y == result->pt.y) result = result->prev;
    if (!IsMaxima(*result)) result = nullptr; // not a maxima
    return result;
  }

  Active* GetMaximaPair(const Active& e)
  {
    Active* e2;
    e2 = e.next_in_ael;
    while (e2)
    {
      if (e2->vertex_top == e.vertex_top) return e2;  // Found!
      e2 = e2->next_in_ael;
    }
    return nullptr;
  }

  inline int PointCount(OutPt* op)
  {
    OutPt* op2 = op;
    int cnt = 0;
    do
    {
      op2 = op2->next;
      ++cnt;
    } while (op2 != op);
    return cnt;
  }

  inline OutPt* ClipperBase::DuplicateOp(OutPt* op, bool insert_after)
  {
    OutPt* result = NewOutPt(op->pt, op->outrec);
    if (insert_after)
    {
      result->next = op->next;
      result->next->prev = result;
      result->prev = op;
      op->next = result;
    }
    else
    {
      result->prev = op->prev;
      result->prev->next = result;
      result->next = op;
      op->prev = result;
    }
    return result;
  }

  inline OutPt* ClipperBase::DisposeOutPt(OutPt* op)
  {
    OutPt* result = op->next;
    op->prev->next = op->next;
    op->next->prev = op->prev;
    outpt_nodes_.Give(op);
    return result;
  }


  inline void DisposeOutPts(OutRec* outrec)
  {
    outrec->pts = nullptr;
  }


  struct IntersectListSorter {
    bool operator()(const IntersectNode& a, const IntersectNode& b) const
    {
      //note different inequality tests ...
      return (a.pt.y == b.pt.y) ? (a.pt.x < b.pt.x) : (a.pt.y > b.pt.y);
    }
  };


  inline void SetSides(OutRec& outrec, Active& start_edge, Active& end_edge)
  {
    outrec.front_edge = &start_edge;
    outrec.back_edge = &end_edge;
  }


  void SwapOutrecs(Active& e1, Active& e2)
  {
    OutRec* or1 = e1.outrec;
    OutRec* or2 = e2.outrec;
    if (or1 == or2)
    {
      Active* e = or1->front_edge;
      or1->front_edge = or1->back_edge;
      or1->back_edge = e;
      return;
    }
    if (or1)
    {
      if (&e1 == or1->front_edge)
        or1->front_edge = &e2;
      else
        or1->back_edge = &e2;
    }
    if (or2)
    {
      if (&e2 == or2->front_edge)
        or2->front_edge = &e1;
      else
        or2->back_edge = &e1;
    }
    e1.outrec = or2;
    e2.outrec = or1;
  }


  double Area(OutPt* op)
  {
    //https://en.wikipedia.org/wiki/Shoelace_formula
    double result = 0.0;
    OutPt* op2 = op;
    do
    {
      result += static_cast<double>(op2->prev->pt.y + op2->pt.y) *
        static_cast<double>(op2->prev->pt.x - op2->pt.x);
      op2 = op2->next;
    } while (op2 != op);
    return result * 0.5;
  }

  inline double AreaTriangle(const Point64& pt1,
    const Point64& pt2, const Point64& pt3)
  {
    return (static_cast<double>(pt3.y + pt1.y) * static_cast<double>(pt3.x - pt1.x) +
      static_cast<double>(pt1.y + pt2.y) * static_cast<double>(pt1.x - pt2.x) +
      static_cast<double>(pt2.y + pt3.y) * static_cast<double>(pt2.x - pt3.x));
  }

  void ReverseOutPts(OutPt* op)
  {
    if (!op) return;

    OutPt* op1 = op;
    OutPt* op2;

    do
    {
      op2 = op1->next;
      op1->next = op1->prev;
      op1->prev = op2;
      op1 = op2;
    } while (op1 != op);
  }

  inline void SwapSides(OutRec& outrec)
  {
    Active* e2 = outrec.front_edge;
    outrec.front_edge = outrec.back_edge;
    outrec.back_edge = e2;
    outrec.pts = outrec.pts->next;
  }

  inline OutRec* GetRealOutRec(OutRec* outrec)
  {
    while (outrec && !outrec->pts) outrec = outrec->owner;
    return outrec;
  }

  inline bool IsValidOwner(OutRec* outrec, OutRec* testOwner)
  {
    // prevent outrec owning itself either directly or indirectly
    while (testOwner && testOwner != outrec) testOwner = testOwner->owner;
    return !testOwner;
  }

  inline void UncoupleOutRec(const Active& ae)
  {
    OutRec* outrec = ae.outrec;
    if (!outrec) return;
    outrec->front_edge->outrec = nullptr;
    outrec->back_edge->outrec = nullptr;
    outrec->front_edge = nullptr;
    outrec->back_edge = nullptr;
  }


  inline bool PtsReallyClose(const Point64& pt1, const Point64& pt2)
  {
    return (std::llabs(pt1.x - pt2.x) < 2) && (std::llabs(pt1.y - pt2.y) < 2);
  }

  inline bool IsVerySmallTriangle(const OutPt& op)
  {
    return op.next->next == op.prev &&
      (PtsReallyClose(op.prev->pt, op.next->pt) ||
        PtsReallyClose(op.pt, op.next->pt) ||
        PtsReallyClose(op.pt, op.prev->pt));
  }

  inline bool IsValidClosedPath(const OutPt* op)
  {
    return op && (op->next != op) && (op->next != op->prev) &&
      !IsVerySmallTriangle(*op);
  }

  inline bool OutrecIsAscending(const Active* hotEdge)
  {
    return (hotEdge == hotEdge->outrec->front_edge);
  }

  inline void SwapFrontBackSides(OutRec& outrec)
  {
    Active* tmp = outrec.front_edge;
    outrec.front_edge = outrec.back_edge;
    outrec.back_edge = tmp;
    outrec.pts = outrec.pts->next;
  }

  inline bool EdgesAdjacentInAEL(const IntersectNode& inode)
  {
    return (inode.edge1->next_in_ael == inode.edge2) || (inode.edge1->prev_in_ael == inode.edge2);
  }

  inline bool IsJoined(const Active& e)
  {
    return e.join_with != JoinWith::NoJoin;
  }

  inline void SetOwner(OutRec* outrec, OutRec* new_owner)
  {
    //precondition1: new_owner is never null
    new_owner->owner = GetRealOutRec(new_owner->owner);
    OutRec* tmp = new_owner;
    while (tmp && tmp != outrec) tmp = tmp->owner;
    if (tmp) new_owner->owner = outrec->owner;
    outrec->owner = new_owner;
  }

  static PointInPolygonResult PointInOpPolygon(const Point64& pt, OutPt* op)
  {
    if (op == op->next || op->prev == op->next)
      return PointInPolygonResult::IsOutside;

    OutPt* op2 = op;
    do
    {
      if (op->pt.y != pt.y) break;
      op = op->next;
    } while (op != op2);
    if (op->pt.y == pt.y) // not a proper polygon
      return PointInPolygonResult::IsOutside;

    bool is_above = op->pt.y < pt.y, starting_above = is_above;
    int val = 0;
    op2 = op->next;
    while (op2 != op)
    {
      if (is_above)
        while (op2 != op && op2->pt.y < pt.y) op2 = op2->next;
      else
        while (op2 != op && op2->pt.y > pt.y) op2 = op2->next;
      if (op2 == op) break;

      // must have touched or crossed the pt.Y horizontal
      // and this must happen an even number of times

      if (op2->pt.y == pt.y) // touching the horizontal
      {
        if (op2->pt.x == pt.x || (op2->pt.y == op2->prev->pt.y &&
          (pt.x < op2->prev->pt.x) != (pt.x < op2->pt.x)))
          return PointInPolygonResult::IsOn;

        op2 = op2->next;
        if (op2 == op) break;
        continue;
      }

      if (pt.x < op2->pt.x && pt.x < op2->prev->pt.x);
      // do nothing because
      // we're only interested in edges crossing on the left
      else if ((pt.x > op2->prev->pt.x && pt.x > op2->pt.x))
        val = 1 - val; // toggle val
      else
      {
        int i = CrossProductSign(op2->prev->pt, op2->pt, pt);
        if (i == 0) return PointInPolygonResult::IsOn;
        if ((i < 0) == is_above) val = 1 - val;
      }
      is_above = !is_above;
      op2 = op2->next;
    }

    if (is_above != starting_above)
    {
      int i = CrossProductSign(op2->prev->pt, op2->pt, pt);
      if (i == 0) return PointInPolygonResult::IsOn;
      if ((i < 0) == is_above) val = 1 - val;
    }

    if (val == 0) return PointInPolygonResult::IsOutside;
    else return PointInPolygonResult::IsInside;
  }

  inline Path64 GetCleanPath(OutPt* op)
  {
    Path64 result;
    OutPt* op2 = op;
    while (op2->next != op &&
      ((op2->pt.x == op2->next->pt.x && op2->pt.x == op2->prev->pt.x) ||
        (op2->pt.y == op2->next->pt.y && op2->pt.y == op2->prev->pt.y))) op2 = op2->next;
    result.emplace_back(op2->pt);
    OutPt* prevOp = op2;
    op2 = op2->next;
    while (op2 != op)
    {
      if ((op2->pt.x != op2->next->pt.x || op2->pt.x != prevOp->pt.x) &&
        (op2->pt.y != op2->next->pt.y || op2->pt.y != prevOp->pt.y))
      {
        result.emplace_back(op2->pt);
        prevOp = op2;
      }
      op2 = op2->next;
    }
    return result;
  }

  static PointInPolygonResult PointInFlatPolygon(const Point64& pt, const OutRec& outrec)
  {
    const Point64* const points = outrec.flat;
    const Point64* prev = points + outrec.flat_size - 1;
    if (prev->y == pt.y) return PointInOpPolygon(pt, outrec.pts);
    bool prev_above = prev->y < pt.y, inside = false;
    for (const Point64* point = points; point != points + outrec.flat_size; prev = point++)
    {
      const bool above = point->y < pt.y;
      if (point->y == pt.y) return PointInOpPolygon(pt, outrec.pts);
      if (above == prev_above) continue;
      if (pt.x > prev->x && pt.x > point->x) inside = !inside;
      else if (!(pt.x < prev->x && pt.x < point->x))
      {
        const int side = CrossProductSign(*prev, *point, pt);
        if (side == 0) return PointInPolygonResult::IsOn;
        if ((side < 0) == prev_above) inside = !inside;
      }
      prev_above = above;
    }
    return inside ? PointInPolygonResult::IsInside : PointInPolygonResult::IsOutside;
  }

  template <class Locate>
  static bool Path2ContainsPath1(OutPt* op1, OutPt* op2, Locate locate)
  {
    // this function accommodates rounding errors that 
    // can cause path micro intersections
    PointInPolygonResult pip = PointInPolygonResult::IsOn;
    OutPt* op = op1;
    do {
      switch (locate(op->pt))
      {
      case PointInPolygonResult::IsOutside:
        if (pip == PointInPolygonResult::IsOutside) return false;
        pip = PointInPolygonResult::IsOutside;
        break;
      case PointInPolygonResult::IsInside:
        if (pip == PointInPolygonResult::IsInside) return true;
        pip = PointInPolygonResult::IsInside;
        break;
      default: break;
      }
      op = op->next;
    } while (op != op1);
    // result unclear, so try again using cleaned paths
    return Path2ContainsPath1(GetCleanPath(op1), GetCleanPath(op2)); // (#973)
  }

  static bool Path2ContainsPath1(OutPt* op1, OutPt* op2)
  {
    return Path2ContainsPath1(op1, op2, [op2](const Point64& pt) { return PointInOpPolygon(pt, op2); });
  }

  static bool Path2ContainsPath1(OutPt* op1, const OutRec& outrec)
  {
    if (outrec.flat_size < 3) return Path2ContainsPath1(op1, outrec.pts);
    return Path2ContainsPath1(op1, outrec.pts, [&outrec](const Point64& pt) { return PointInFlatPolygon(pt, outrec); });
  }

  void AddLocMin(LocalMinimaList& list, NodeArena& nodes,
    Vertex& vert, PathType polytype, bool is_open)
  {
    //make sure the vertex is added only once ...
    if ((VertexFlags::LocalMin & vert.flags) != VertexFlags::Empty) return;

    vert.flags = (vert.flags | VertexFlags::LocalMin);
    list.push_back(new (nodes.Take()) LocalMinima(&vert, polytype, is_open));
  }

  static void FinalizePathVertices(Vertex* v0, Vertex* prev_v, int cnt,
    PathType polytype, bool is_open, LocalMinimaList& locMinList, NodeArena& locMinNodes)
  {
    if (cnt < 2 || (cnt == 2 && !is_open)) return;

    bool going_up, going_up0;
    Vertex* curr_v;
    if (is_open)
    {
      curr_v = v0->next;
      while (curr_v != v0 && curr_v->pt.y == v0->pt.y)
        curr_v = curr_v->next;
      going_up = curr_v->pt.y <= v0->pt.y;
      if (going_up)
      {
        v0->flags = VertexFlags::OpenStart;
        AddLocMin(locMinList, locMinNodes, *v0, polytype, true);
      }
      else
        v0->flags = VertexFlags::OpenStart | VertexFlags::LocalMax;
    }
    else
    {
      prev_v = v0->prev;
      while (prev_v != v0 && prev_v->pt.y == v0->pt.y)
        prev_v = prev_v->prev;
      if (prev_v == v0)
        return;
      going_up = prev_v->pt.y > v0->pt.y;
    }

    going_up0 = going_up;
    Vertex* const last_v = v0->prev;
    int64_t prev_y = v0->pt.y;
    for (prev_v = v0; prev_v != last_v; ++prev_v)
    {
      const int64_t curr_y = prev_v[1].pt.y;
      if (going_up ? curr_y > prev_y : curr_y < prev_y)
      {
        if (going_up)
          prev_v->flags = (prev_v->flags | VertexFlags::LocalMax);
        else
          AddLocMin(locMinList, locMinNodes, *prev_v, polytype, is_open);
        going_up = !going_up;
      }
      prev_y = curr_y;
    }

    if (is_open)
    {
      prev_v->flags = prev_v->flags | VertexFlags::OpenEnd;
      if (going_up)
        prev_v->flags = prev_v->flags | VertexFlags::LocalMax;
      else
        AddLocMin(locMinList, locMinNodes, *prev_v, polytype, is_open);
    }
    else if (going_up != going_up0)
    {
      if (going_up0) AddLocMin(locMinList, locMinNodes, *prev_v, polytype, false);
      else prev_v->flags = prev_v->flags | VertexFlags::LocalMax;
    }
  }

  static inline Point64 PointAt(const PathView64& path, size_t i)
  {
    return Point64(path.xy[i * 2], path.xy[i * 2 + 1]);
  }

#ifdef CLIPPER2_LANES
  static_assert(sizeof(Vertex) == 40 && offsetof(Vertex, pt) == 0 && offsetof(Vertex, next) == 16 &&
    offsetof(Vertex, prev) == 24 && offsetof(Vertex, flags) == 32);

  LANE_TARGET static inline void StoreVertices(Vertex* out, const int64_t* xy, size_t used)
  {
    const __mmask8 none = 0, all = 0xff;
    const __m512i low = _mm512_maskz_loadu_epi64(used >= 4 ? all : static_cast<__mmask8>((1u << (2 * used)) - 1), xy);
    const __m512i high = _mm512_maskz_loadu_epi64(used >= 8 ? all : used > 4 ? static_cast<__mmask8>((1u << (2 * used - 8)) - 1) : none, xy + 8);
    const __m512i base = _mm512_set1_epi64(reinterpret_cast<int64_t>(out));
    const __m512i links_low = _mm512_add_epi64(base, _mm512_setr_epi64(40, -40, 80, 0, 120, 40, 160, 80));
    const __m512i links_high = _mm512_add_epi64(base, _mm512_setr_epi64(200, 120, 240, 160, 280, 200, 320, 240));
    const __m512i rows[5] = {
      _mm512_maskz_permutex2var_epi64(0xef, low, _mm512_setr_epi64(0, 1, 8, 9, 0, 2, 3, 10), links_low),
      _mm512_maskz_permutex2var_epi64(0xbd, low, _mm512_setr_epi64(11, 0, 4, 5, 12, 13, 0, 6), links_low),
      _mm512_mask_mov_epi64(
        _mm512_maskz_permutex2var_epi64(0x07, low, _mm512_setr_epi64(7, 14, 15, 0, 0, 0, 0, 0), links_low), 0xf0,
        _mm512_permutex2var_epi64(high, _mm512_setr_epi64(0, 0, 0, 0, 0, 1, 8, 9), links_high)),
      _mm512_maskz_permutex2var_epi64(0xde, high, _mm512_setr_epi64(0, 2, 3, 10, 11, 0, 4, 5), links_high),
      _mm512_maskz_permutex2var_epi64(0x7b, high, _mm512_setr_epi64(12, 13, 0, 6, 7, 14, 15, 0), links_high)
    };
    int64_t* const words = reinterpret_cast<int64_t*>(out);
    const uint64_t mask = (uint64_t(1) << (5 * std::min<size_t>(used, 8))) - 1;
    for (int row = 0; row < 5; ++row)
      _mm512_mask_storeu_epi64(words + 8 * row, static_cast<__mmask8>(mask >> (8 * row)), rows[row]);
  }

  LANE_TARGET static bool AddPathWide(const int64_t* xy, size_t count, PathType polytype, bool is_open,
    Vertex*& v, LocalMinimaList& locMinList, NodeArena& locMinNodes)
  {
    if (count < 5) return false;
    Vertex* const first = v;
    const size_t used = count - (!is_open && xy[0] == xy[2 * count - 2] && xy[1] == xy[2 * count - 1]);
    size_t back = used - 1;
    while (back > 0 && xy[2 * back + 1] == xy[1]) --back;
    unsigned up = xy[2 * back + 1] > xy[1];
    const bool flat = back == 0;
    const size_t minima = locMinList.size();
    int64_t tail[20];
    for (size_t i = 0; i < used; i += 8)
    {
      const size_t here = std::min<size_t>(8, used - i);
      const int64_t* points = xy + 2 * i;
      if (i + 10 > used)
      {
        std::memcpy(tail, points, 2 * here * sizeof(int64_t));
        for (size_t k = here; k < 10; ++k)
        {
          const size_t wrapped = i + k < used ? i + k : 0;
          tail[2 * k] = xy[2 * wrapped];
          tail[2 * k + 1] = xy[2 * wrapped + 1];
        }
        points = tail;
      }
      __m512i x, y, next_x, next_y;
      Unzip(points, x, y);
      Unzip(points + 2, next_x, next_y);
      const unsigned mask = (1u << here) - 1;
      const unsigned links = is_open && i + here == used ? mask >> 1 : mask;
      if (_mm512_cmpeq_epi64_mask(x, next_x) & _mm512_cmpeq_epi64_mask(y, next_y) & links)
      {
        locMinList.resize(minima);
        return false;
      }
      StoreVertices(first + i, points, here);
      if (is_open || flat) continue;
      const unsigned rises = _mm512_cmplt_epi64_mask(next_y, y) & mask;
      const unsigned level = _mm512_cmpeq_epi64_mask(next_y, y) & mask;
      unsigned heading = rises;
      if (level)
        for (size_t k = 0; k < here; ++k)
          if (level >> k & 1) heading |= (k ? heading >> (k - 1) & 1 : up) << k;
      for (unsigned turns = (heading ^ (heading << 1 | up)) & mask; turns; turns &= turns - 1)
      {
        const unsigned k = static_cast<unsigned>(__builtin_ctz(turns));
        Vertex& vertex = first[i + k];
        if (heading >> k & 1) AddLocMin(locMinList, locMinNodes, vertex, polytype, false);
        else vertex.flags = VertexFlags::LocalMax;
      }
      up = heading >> (here - 1) & 1;
    }
    first->prev = first + used - 1;
    first[used - 1].next = first;
    v = first + count;
    if (is_open) FinalizePathVertices(first, first + used - 1, static_cast<int>(count), polytype, true, locMinList, locMinNodes);
    return true;
  }

  LANE_TARGET static Rect64 BoundsWide(const int64_t* xy, size_t count)
  {
    __m512i least = _mm512_set1_epi64(std::numeric_limits<int64_t>::max());
    __m512i most = _mm512_set1_epi64(std::numeric_limits<int64_t>::lowest());
    for (size_t i = 0; i < count; i += 4)
    {
      const __mmask8 mask = static_cast<__mmask8>(count - i >= 4 ? 0xff : (1u << (2 * (count - i))) - 1);
      const __m512i points = _mm512_maskz_loadu_epi64(mask, xy + 2 * i);
      least = _mm512_mask_min_epi64(least, mask, least, points);
      most = _mm512_mask_max_epi64(most, mask, most, points);
    }
    return Rect64(_mm512_mask_reduce_min_epi64(0x55, least), _mm512_mask_reduce_min_epi64(0xaa, least),
      _mm512_mask_reduce_max_epi64(0x55, most), _mm512_mask_reduce_max_epi64(0xaa, most));
  }
#endif

  static Rect64 BoundsOf(const int64_t* xy, size_t count)
  {
#ifdef CLIPPER2_LANES
    if (use_lanes && count > 0) return BoundsWide(xy, count);
#endif
    Rect64 box(false);
    for (size_t i = 0; i < count; ++i)
    {
      box.left = std::min(box.left, xy[2 * i]);
      box.right = std::max(box.right, xy[2 * i]);
      box.top = std::min(box.top, xy[2 * i + 1]);
      box.bottom = std::max(box.bottom, xy[2 * i + 1]);
    }
    return box;
  }

  static void AddPath_(const PathView64& path, PathType polytype, bool is_open,
    Vertex*& v, LocalMinimaList& locMinList, NodeArena& locMinNodes)
  {
    if (path.count == 0) return;
#ifdef CLIPPER2_LANES
    if (use_lanes && AddPathWide(path.xy, path.count, polytype, is_open, v, locMinList, locMinNodes)) return;
#endif
    Vertex* v0 = v, * curr_v = v, * prev_v = nullptr;
    v->prev = nullptr;
    int cnt = 0;
    for (size_t i = 0; i < path.count; ++i)
    {
      const Point64 pt = PointAt(path, i);
      if (prev_v)
      {
        if (prev_v->pt == pt) continue;
        prev_v->next = curr_v;
      }
      curr_v->prev = prev_v;
      curr_v->pt = pt;
      curr_v->flags = VertexFlags::Empty;
      prev_v = curr_v++;
      cnt++;
    }
    if (!prev_v || !prev_v->prev) return;
    if (!is_open && prev_v->pt == v0->pt)
      prev_v = prev_v->prev;
    prev_v->next = v0;
    v0->prev = prev_v;
    v = curr_v;
    FinalizePathVertices(v0, prev_v, cnt, polytype, is_open, locMinList, locMinNodes);
  }

  static Vertex* AllocVertices(size_t count, std::vector<Vertex*>& vertexLists,
    Vertex*& slab, size_t& slab_cap, size_t& slab_used)
  {
    if (slab && count <= slab_cap - slab_used)
    {
      Vertex* out = slab + slab_used;
      slab_used += count;
      return out;
    }
    if (!slab && count <= 2048)
    {
      const size_t cap = count > 512 ? 2048 : 512;
      slab = static_cast<Vertex*>(Vertex::operator new[](cap * sizeof(Vertex)));
      slab_cap = cap;
      slab_used = count;
      return slab;
    }
    Vertex* vertices = static_cast<Vertex*>(Vertex::operator new[](count * sizeof(Vertex)));
    vertexLists.emplace_back(vertices);
    return vertices;
  }

  static void AddPaths64_(const Paths64& paths, PathType polytype, bool is_open,
    std::vector<Vertex*>& vertexLists, LocalMinimaList& locMinList, NodeArena& locMinNodes,
    Vertex*& slab, size_t& slab_cap, size_t& slab_used)
  {
    size_t total_vertex_count = 0;
    for (const Path64& path : paths) total_vertex_count += path.size();
    if (total_vertex_count == 0) return;

    Vertex* v = AllocVertices(total_vertex_count, vertexLists, slab, slab_cap, slab_used);
    for (const Path64& path : paths)
    {
      Vertex* v0 = v, * curr_v = v, * prev_v = nullptr;
      if (path.empty()) continue;
#ifdef CLIPPER2_LANES
      if (use_lanes && AddPathWide(&path.front().x, path.size(), polytype, is_open, v, locMinList, locMinNodes)) continue;
#endif

      v->prev = nullptr;
      int cnt = 0;
      for (const Point64& pt : path)
      {
        if (prev_v)
        {
          if (prev_v->pt == pt) continue;
          prev_v->next = curr_v;
        }
        curr_v->prev = prev_v;
        curr_v->pt = pt;
        curr_v->flags = VertexFlags::Empty;
        prev_v = curr_v++;
        cnt++;
      }
      if (!prev_v || !prev_v->prev) continue;
      if (!is_open && prev_v->pt == v0->pt)
        prev_v = prev_v->prev;
      prev_v->next = v0;
      v0->prev = prev_v;
      v = curr_v;
      FinalizePathVertices(v0, prev_v, cnt, polytype, is_open, locMinList, locMinNodes);
    }
  }

  static void AddPaths64View_(const PathView64* paths, size_t path_count, PathType polytype, bool is_open,
    std::vector<Vertex*>& vertexLists, LocalMinimaList& locMinList, NodeArena& locMinNodes,
    Vertex*& slab, size_t& slab_cap, size_t& slab_used)
  {
    size_t total_vertex_count = 0;
    for (size_t i = 0; i < path_count; ++i) total_vertex_count += paths[i].count;
    if (total_vertex_count == 0) return;

    Vertex* v = AllocVertices(total_vertex_count, vertexLists, slab, slab_cap, slab_used);
    for (size_t i = 0; i < path_count; ++i)
      AddPath_(paths[i], polytype, is_open, v, locMinList, locMinNodes);
  }

  void AddPaths_(const Paths64& paths, PathType polytype, bool is_open,
    std::vector<Vertex*>& vertexLists, LocalMinimaList& locMinList, NodeArena& locMinNodes)
  {
    Vertex* no_slab = nullptr;
    size_t no_cap = 0, no_used = 0;
    AddPaths64_(paths, polytype, is_open, vertexLists, locMinList, locMinNodes, no_slab, no_cap, no_used);
    if (no_slab) vertexLists.emplace_back(no_slab);
  }

  static const int64_t near_margin = 1000;
  static const int64_t no_level = std::numeric_limits<int64_t>::max();

  static inline bool Meets(const Rect64& a, const Rect64& b)
  {
    return a.left <= b.right && b.left <= a.right && a.top <= b.bottom && b.top <= a.bottom;
  }

  static Rect64 SolutionArea(ClipType ct, const Rect64& subject, const Rect64& clip)
  {
    if (ct != ClipType::Intersection) return subject;
    Rect64 result(false);
    result.left = std::max(subject.left, clip.left);
    result.right = std::min(subject.right, clip.right);
    result.top = std::max(subject.top, clip.top);
    result.bottom = std::min(subject.bottom, clip.bottom);
    return result;
  }

  static Rect64 Widened(Rect64 area)
  {
    area.left -= near_margin;
    area.right += near_margin;
    return area;
  }

  PathIndex64::PathIndex64(std::vector<PathView64> paths, PathType polytype, bool is_open)
    : paths_(std::move(paths)), polytype_(polytype), is_open_(is_open)
  {
    boxes_.reserve(paths_.size());
    for (const PathView64& path : paths_)
    {
      const Rect64 box = BoundsOf(path.xy, path.count);
      boxes_.push_back(box);
      if (path.count == 0) continue;
      vertex_count_ += path.count;
      box_.left = std::min(box_.left, box.left);
      box_.right = std::max(box_.right, box.right);
      box_.top = std::min(box_.top, box.top);
      box_.bottom = std::max(box_.bottom, box.bottom);
    }
  }

  PathIndex64::~PathIndex64()
  {
    if (vertices_) Vertex::operator delete[](vertices_);
  }

  double PathIndex64::Work(const Rect64& zone) const
  {
    double result = 0;
    for (size_t i = 0; i < boxes_.size(); ++i)
    {
      if (paths_[i].count == 0) continue;
      const Rect64& box = boxes_[i];
      const int64_t overlap = std::min(box.bottom, zone.bottom) - std::max(box.top, zone.top);
      if (overlap < 0) continue;
      const double share = static_cast<double>(overlap + 1) / static_cast<double>(box.bottom - box.top + 1);
      result += static_cast<double>(paths_[i].count) * share * (Meets(box, zone) ? 1.0 : 0.15);
    }
    return result;
  }

  bool PathIndex64::WorthNarrowing(ClipType ct, const PathIndex64& subject, const PathIndex64& clip)
  {
    if (ct != ClipType::Intersection && ct != ClipType::Difference) return false;
    double share = 0.6;
#ifndef USINGZ
    if (FlatSweepReady()) share = 0.15;
#endif
    const Rect64 zone = Widened(SolutionArea(ct, subject.box_, clip.box_));
    return subject.Work(zone) + clip.Work(zone) < share * static_cast<double>(subject.vertex_count_ + clip.vertex_count_);
  }

  bool PathIndex64::IsScanned(size_t path) const
  {
    const PathView64& pts = paths_[path];
    if (pts.count == 0 || (!is_open_ && boxes_[path].top == boxes_[path].bottom)) return false;
    int runs = 1;
    for (size_t i = 1; i < pts.count && runs < 3; ++i)
      if (PointAt(pts, i) != PointAt(pts, i - 1)) ++runs;
    return runs >= (is_open_ ? 2 : 3);
  }

  void PathIndex64::AddBounds(size_t path, Vertex*& vertices)
  {
    Vertex* base = vertices;
    const size_t first = minima_.size();
    AddPath_(paths_[path], polytype_, is_open_, vertices, minima_, minima_nodes_);
    if (minima_.size() == first) return;
    const size_t count = static_cast<size_t>(base->prev - base) + 1;
    for (size_t i = first; i < minima_.size(); ++i)
    {
      const Point64& pt = minima_[i]->vertex->pt;
      bounds_.push_back({ pt.y, pt.x, minima_[i], base, count, path, { 0, 0 }, { 0, 0 } });
    }
  }

  void PathIndex64::Finish()
  {
    std::stable_sort(bounds_.begin(), bounds_.end(),
      [](const Bound& a, const Bound& b) { return a.y != b.y ? a.y > b.y : a.x < b.x; });
    std::sort(levels_.begin(), levels_.end(), std::greater<int64_t>());
  }

  void PathIndex64::BuildAll()
  {
    complete_ = true;
    if (!vertex_count_) return;
    vertices_ = static_cast<Vertex*>(Vertex::operator new[](vertex_count_ * sizeof(Vertex)));
    levels_.reserve(vertex_count_);
    Vertex* v = vertices_;
    for (size_t i = 0; i < paths_.size(); ++i)
    {
      if (!IsScanned(i)) continue;
      AddBounds(i, v);
      for (size_t k = 0; k < paths_[i].count; ++k) levels_.push_back(paths_[i].xy[2 * k + 1]);
    }
    for (Bound& bound : bounds_)
      for (int side = 0; side < 2 && !is_open_; ++side)
      {
        const Vertex* vertex = bound.minima->vertex;
        do
        {
          vertex = side ? vertex->next : vertex->prev;
          ++bound.reach[side];
        } while (!IsMaxima(*vertex));
        bound.peak[side] = vertex->pt.y;
      }
    Finish();
    levels_.erase(std::unique(levels_.begin(), levels_.end()), levels_.end());
  }

  int64_t PathIndex64::LevelBelow(int64_t y) const
  {
    if (complete_)
    {
      auto it = std::lower_bound(levels_.begin(), levels_.end(), y, std::greater<int64_t>());
      return it == levels_.begin() ? no_level : *(it - 1);
    }
    int64_t result = no_level;
    for (size_t i = 0; i < boxes_.size(); ++i)
      if (boxes_[i].bottom > y && IsScanned(i))
        for (size_t k = 0; k < paths_[i].count; ++k)
        {
          const int64_t level = paths_[i].xy[2 * k + 1];
          if (level > y && level < result) result = level;
        }
    return result;
  }

  void PathIndex64::Collect(const Rect64& zone, int64_t start)
  {
    if (complete_) return;
    size_t count = 0;
    for (size_t i = 0; i < boxes_.size(); ++i)
      if (Meets(boxes_[i], zone)) count += paths_[i].count;
    if (count) vertices_ = static_cast<Vertex*>(Vertex::operator new[](count * sizeof(Vertex)));
    Vertex* v = vertices_;
    for (size_t i = 0; i < boxes_.size(); ++i)
    {
      const Rect64& box = boxes_[i];
      if (Meets(box, zone)) AddBounds(i, v);
      else if (box.top < start && box.bottom >= zone.top && IsScanned(i))
        for (size_t k = 0; k < paths_[i].count; ++k)
        {
          const int64_t level = paths_[i].xy[2 * k + 1];
          if (level < start && level >= zone.top) levels_.push_back(level);
        }
    }
    Finish();
  }

  Vertex* PathIndex64::FindTop(const Bound& bound, int side, int64_t y) const
  {
    Vertex* vertex = bound.minima->vertex;
    if (!complete_)
      for (;;)
      {
        vertex = side ? vertex->next : vertex->prev;
        if (vertex->pt.y <= y) return vertex;
        if (IsMaxima(*vertex)) return nullptr;
      }
    if (bound.peak[side] > y) return nullptr;
    const size_t origin = static_cast<size_t>(vertex - bound.base);
    const auto at = [&](size_t step) {
      const size_t i = side ? origin + step : origin + bound.count - step;
      return bound.base + (i >= bound.count ? i - bound.count : i);
    };
    size_t low = 1, high = bound.reach[side];
    while (low < high)
    {
      const size_t mid = (low + high) / 2;
      if (at(mid)->pt.y <= y) high = mid;
      else low = mid + 1;
    }
    return at(low);
  }

  //------------------------------------------------------------------------------
  // ReuseableDataContainer64 methods ...
  //------------------------------------------------------------------------------

  void ReuseableDataContainer64::AddLocMin(Vertex& vert, PathType polytype, bool is_open)
  {
    //make sure the vertex is added only once ...
    if ((VertexFlags::LocalMin & vert.flags) != VertexFlags::Empty) return;

    vert.flags = (vert.flags | VertexFlags::LocalMin);
    minima_list_.push_back(new (minima_nodes_.Take()) LocalMinima(&vert, polytype, is_open));
  }

  void ReuseableDataContainer64::AddPaths(const Paths64& paths,
    PathType polytype, bool is_open)
  {
    AddPaths_(paths, polytype, is_open, vertex_lists_, minima_list_, minima_nodes_);
  }

  ReuseableDataContainer64::~ReuseableDataContainer64()
  {
    Clear();
  }

  void ReuseableDataContainer64::Clear()
  {
    minima_list_.clear();
    minima_nodes_.Reset();
    for (auto v : vertex_lists_) Vertex::operator delete[](v);
    vertex_lists_.clear();
  }

  //------------------------------------------------------------------------------
  // ClipperBase methods ...
  //------------------------------------------------------------------------------

  ClipperBase::~ClipperBase()
  {
    Clear();
  }

  void ClipperBase::CleanUp()
  {
    in_lanes_ = false;
    actives_ = nullptr;
    active_count_ = 0;
    side_active_[0] = side_active_[1] = 0;
    active_nodes_.Reset();
    scanline_list_.clear();
    ending_count_ = 0;
    intersect_nodes_.clear();
    DisposeAllOutRecs();
    outpt_nodes_.Reset();
    horz_seg_list_.clear();
    horz_join_list_.clear();
  }

  void ClipperBase::CleanUpReuse()
  {
    in_lanes_ = false;
#ifndef USINGZ
    if (sweep_done_)
    {
      sweep_done_ = false;
      return;
    }
#endif
    actives_ = nullptr;
    active_count_ = 0;
    side_active_[0] = side_active_[1] = 0;
    active_nodes_.Reuse();
    scanline_list_.clear();
    ending_count_ = 0;
    intersect_nodes_.clear();
    DisposeAllOutRecsReuse();
    outpt_nodes_.Reuse();
    horz_seg_list_.clear();
    horz_join_list_.clear();
  }

  void ClipperBase::Clear()
  {
#ifndef USINGZ
    SweepRelease();
#endif
    CleanUp();
    DisposeVerticesAndLocalMinima();
    current_locmin_iter_ = minima_list_.begin();
    minima_list_sorted_ = false;
    has_open_paths_ = false;
  }

  void ClipperBase::ClearReuse()
  {
#ifndef USINGZ
    if (sweep_)
    {
      SweepRelease();
      has_open_paths_ = false;
      return;
    }
    SweepRelease();
#endif
    CleanUpReuse();
    DisposeVerticesAndLocalMinimaReuse();
    current_locmin_iter_ = minima_list_.begin();
    minima_list_sorted_ = false;
    has_open_paths_ = false;
    if (scanline_list_.capacity() > 4096) std::vector<int64_t>().swap(scanline_list_);
    if (ending_edges_.capacity() > 4096) std::vector<Active*>().swap(ending_edges_);
    if (beam_x_.capacity() > 4096) std::vector<int64_t>().swap(beam_x_);
    if (beam_edges_.capacity() > 4096) std::vector<Active*>().swap(beam_edges_);
    if (node_keys_.capacity() > 4096) std::vector<uint64_t>().swap(node_keys_);
    if (intersect_nodes_.capacity() > 4096) IntersectNodeList().swap(intersect_nodes_);
    if (outrec_list_.capacity() > 4096) OutRecList().swap(outrec_list_);
    if (minima_list_.capacity() > 4096) LocalMinimaList().swap(minima_list_);
  }


  void ClipperBase::Reset()
  {
    if (!minima_list_sorted_)
    {
      SortLocalMinima(minima_list_);
      minima_list_sorted_ = true;
    }
    scanline_locmin_iter_ = minima_list_.cbegin();
    current_locmin_iter_ = minima_list_.begin();
    actives_ = nullptr;
    active_count_ = 0;
    sel_ = nullptr;
    succeeded_ = true;
  }


#ifdef USINGZ
  void ClipperBase::SetZ(const Active& e1, const Active& e2, Point64& ip)
  {
    if (!zCallback_) return;
    // prioritize subject over clip vertices by passing
    // subject vertices before clip vertices in the callback
    if (GetPolyType(e1) == PathType::Subject)
    {
      if (ip == e1.bot) ip.z = e1.bot.z;
      else if (ip == e1.top) ip.z = e1.top.z;
      else if (ip == e2.bot) ip.z = e2.bot.z;
      else if (ip == e2.top) ip.z = e2.top.z;
      else ip.z = DefaultZ;
      zCallback_(e1.bot, e1.top, e2.bot, e2.top, ip);
    }
    else
    {
      if (ip == e2.bot) ip.z = e2.bot.z;
      else if (ip == e2.top) ip.z = e2.top.z;
      else if (ip == e1.bot) ip.z = e1.bot.z;
      else if (ip == e1.top) ip.z = e1.top.z;
      else ip.z = DefaultZ;
      zCallback_(e2.bot, e2.top, e1.bot, e1.top, ip);
    }
  }
#endif

  void ClipperBase::AddPath(const Path64& path, PathType polytype, bool is_open)
  {
    AddPaths(Paths64(1, path), polytype, is_open);
  }

  void ClipperBase::AddPaths(const Paths64& paths, PathType polytype, bool is_open)
  {
    if (is_open) has_open_paths_ = true;
#ifndef USINGZ
    if (SweepAdd(paths, polytype, is_open)) return;
#endif
    minima_list_sorted_ = false;
    AddPaths64_(paths, polytype, is_open, vertex_lists_, minima_list_, minima_nodes_,
      vertex_slab_, vertex_slab_cap_, vertex_slab_used_);
  }

  void ClipperBase::AddPaths64View(const PathView64* paths, size_t path_count, PathType polytype, bool is_open)
  {
    if (is_open) has_open_paths_ = true;
#ifndef USINGZ
    if (SweepAdd(paths, path_count, polytype, is_open)) return;
#endif
    minima_list_sorted_ = false;
    AddPaths64View_(paths, path_count, polytype, is_open, vertex_lists_, minima_list_, minima_nodes_,
      vertex_slab_, vertex_slab_cap_, vertex_slab_used_);
  }

  void ClipperBase::AddReuseableData(const ReuseableDataContainer64& reuseable_data)
  {
#ifndef USINGZ
    SweepToLists();
#endif
    // nb: reuseable_data will continue to own the vertices
    // and remains responsible for their clean up.
    succeeded_ = false;
    minima_list_sorted_ = false;
    LocalMinimaList::const_iterator i;
    for (i = reuseable_data.minima_list_.cbegin(); i != reuseable_data.minima_list_.cend(); ++i)
    {
      minima_list_.push_back(new (minima_nodes_.Take()) LocalMinima((*i)->vertex, (*i)->polytype, (*i)->is_open));
      if ((*i)->is_open) has_open_paths_ = true;
    }
  }

  void ClipperBase::InsertScanline(int64_t y)
  {
    if (in_lanes_) return;
    scanline_list_.emplace_back();
    int64_t* list = scanline_list_.data();
    size_t pos = scanline_list_.size() - 1;
    const size_t stop = pos > 16 ? pos - 16 : 0;
    while (pos > stop && list[pos - 1] > y)
    {
      list[pos] = list[pos - 1];
      --pos;
    }
    if (pos > 0 && list[pos - 1] > y)
    {
      int64_t* place = std::upper_bound(list, list + pos, y);
      std::copy_backward(place, list + pos, list + pos + 1);
      pos = static_cast<size_t>(place - list);
    }
    list[pos] = y;
  }

  bool ClipperBase::PopScanline(int64_t& y)
  {
    const bool from_minima = scanline_locmin_iter_ != minima_list_.cend();
    if (scanline_list_.empty() && !from_minima) return false;
    if (scanline_list_.empty()) y = (*scanline_locmin_iter_)->vertex->pt.y;
    else
    {
      y = scanline_list_.back();
      if (from_minima) y = std::max(y, (*scanline_locmin_iter_)->vertex->pt.y);
      while (!scanline_list_.empty() && scanline_list_.back() == y) scanline_list_.pop_back();
    }
    while (scanline_locmin_iter_ != minima_list_.cend() && (*scanline_locmin_iter_)->vertex->pt.y == y)
      ++scanline_locmin_iter_;
    return true;
  }


  bool ClipperBase::PopLocalMinima(int64_t y, LocalMinima*& local_minima)
  {
    if (current_locmin_iter_ == minima_list_.end() || (*current_locmin_iter_)->vertex->pt.y != y) return false;
    local_minima = *current_locmin_iter_++;
    --side_minima_[static_cast<int>(local_minima->polytype)];
    return true;
  }

  void ClipperBase::DisposeAllOutRecs()
  {
    for (auto outrec : outrec_list_)
    {
      if (outrec->pts) DisposeOutPts(outrec);
      outrec->~OutRec();
    }
    outrec_list_.resize(0);
    outrec_nodes_.Reset();
  }

  void ClipperBase::DisposeAllOutRecsReuse()
  {
    for (auto outrec : outrec_list_)
    {
      if (outrec->pts) DisposeOutPts(outrec);
      outrec->~OutRec();
    }
    outrec_list_.resize(0);
    outrec_nodes_.Reuse();
  }

  void ClipperBase::DisposeVerticesAndLocalMinima()
  {
    minima_list_.clear();
    minima_nodes_.Reset();
    for (auto v : vertex_lists_) Vertex::operator delete[](v);
    vertex_lists_.clear();
    if (vertex_slab_)
    {
      Vertex::operator delete[](vertex_slab_);
      vertex_slab_ = nullptr;
      vertex_slab_cap_ = 0;
      vertex_slab_used_ = 0;
    }
  }

  void ClipperBase::DisposeVerticesAndLocalMinimaReuse()
  {
    minima_list_.clear();
    minima_nodes_.Reuse();
    for (auto v : vertex_lists_) Vertex::operator delete[](v);
    vertex_lists_.clear();
    vertex_slab_used_ = 0;
  }


  void ClipperBase::AddLocMin(Vertex& vert, PathType polytype, bool is_open)
  {
    //make sure the vertex is added only once ...
    if ((VertexFlags::LocalMin & vert.flags) != VertexFlags::Empty) return;

    vert.flags = (vert.flags | VertexFlags::LocalMin);
    minima_list_.push_back(new (minima_nodes_.Take()) LocalMinima(&vert, polytype, is_open));
  }

  bool ClipperBase::IsContributingClosed(const Active& e) const
  {
    switch (fillrule_)
    {
    case FillRule::EvenOdd:
      break;
    case FillRule::NonZero:
      if (abs(e.wind_cnt) != 1) return false;
      break;
    case FillRule::Positive:
      if (e.wind_cnt != 1) return false;
      break;
    case FillRule::Negative:
      if (e.wind_cnt != -1) return false;
      break;
    // Should never happen, but adding this to stop a compiler warning
    default:
      break;
    }

    switch (cliptype_)
    {
    case ClipType::NoClip:
      return false;
    case ClipType::Intersection:
      switch (fillrule_)
      {
      case FillRule::Positive:
        return (e.wind_cnt2 > 0);
      case FillRule::Negative:
        return (e.wind_cnt2 < 0);
      default:
        return (e.wind_cnt2 != 0);
      }
      break;

    case ClipType::Union:
      switch (fillrule_)
      {
      case FillRule::Positive:
        return (e.wind_cnt2 <= 0);
      case FillRule::Negative:
        return (e.wind_cnt2 >= 0);
      default:
        return (e.wind_cnt2 == 0);
      }
      break;

    case ClipType::Difference:
      bool result;
      switch (fillrule_)
      {
      case FillRule::Positive:
        result = (e.wind_cnt2 <= 0);
        break;
      case FillRule::Negative:
        result = (e.wind_cnt2 >= 0);
        break;
      default:
        result = (e.wind_cnt2 == 0);
      }
      if (GetPolyType(e) == PathType::Subject)
        return result;
      else
        return !result;
      break;

    case ClipType::Xor: return true;  break;
    // Should never happen, but adding this to stop a compiler warning
    default:
      break;
    }
    return false;  // we should never get here
  }


  inline bool ClipperBase::IsContributingOpen(const Active& e) const
  {
    bool is_in_clip, is_in_subj;
    switch (fillrule_)
    {
    case FillRule::Positive:
      is_in_clip = e.wind_cnt2 > 0;
      is_in_subj = e.wind_cnt > 0;
      break;
    case FillRule::Negative:
      is_in_clip = e.wind_cnt2 < 0;
      is_in_subj = e.wind_cnt < 0;
      break;
    default:
      is_in_clip = e.wind_cnt2 != 0;
      is_in_subj = e.wind_cnt != 0;
    }

    switch (cliptype_)
    {
    case ClipType::Intersection: return is_in_clip;
    case ClipType::Union: return (!is_in_subj && !is_in_clip);
    default: return !is_in_clip;
    }
  }


  void ClipperBase::SetWindCountForClosedPathEdge(Active& e)
  {
    //Wind counts refer to polygon regions not edges, so here an edge's WindCnt
    //indicates the higher of the wind counts for the two regions touching the
    //edge. (NB Adjacent regions can only ever have their wind counts differ by
    //one. Also, open paths have no meaningful wind directions or counts.)

    Active* e2 = e.prev_in_ael;
    //find the nearest closed path edge of the same PolyType in AEL (heading left)
    PathType pt = GetPolyType(e);
    while (e2 && (GetPolyType(*e2) != pt || IsOpen(*e2))) e2 = e2->prev_in_ael;

    if (!e2)
    {
      e.wind_cnt = e.wind_dx;
      e2 = actives_;
    }
    else if (fillrule_ == FillRule::EvenOdd)
    {
      e.wind_cnt = e.wind_dx;
      e.wind_cnt2 = e2->wind_cnt2;
      e2 = e2->next_in_ael;
    }
    else
    {
      //NonZero, positive, or negative filling here ...
      //if e's WindCnt is in the SAME direction as its WindDx, then polygon
      //filling will be on the right of 'e'.
      //NB neither e2.WindCnt nor e2.WindDx should ever be 0.
      if (e2->wind_cnt * e2->wind_dx < 0)
      {
        //opposite directions so 'e' is outside 'e2' ...
        if (abs(e2->wind_cnt) > 1)
        {
          //outside prev poly but still inside another.
          if (e2->wind_dx * e.wind_dx < 0)
            //reversing direction so use the same WC
            e.wind_cnt = e2->wind_cnt;
          else
            //otherwise keep 'reducing' the WC by 1 (ie towards 0) ...
            e.wind_cnt = e2->wind_cnt + e.wind_dx;
        }
        else
          //now outside all polys of same polytype so set own WC ...
          e.wind_cnt = (IsOpen(e) ? 1 : e.wind_dx);
      }
      else
      {
        //'e' must be inside 'e2'
        if (e2->wind_dx * e.wind_dx < 0)
          //reversing direction so use the same WC
          e.wind_cnt = e2->wind_cnt;
        else
          //otherwise keep 'increasing' the WC by 1 (ie away from 0) ...
          e.wind_cnt = e2->wind_cnt + e.wind_dx;
      }
      e.wind_cnt2 = e2->wind_cnt2;
      e2 = e2->next_in_ael;  // ie get ready to calc WindCnt2
    }

    //update wind_cnt2 ...
    if (fillrule_ == FillRule::EvenOdd)
      while (e2 != &e)
      {
        if (GetPolyType(*e2) != pt && !IsOpen(*e2))
          e.wind_cnt2 = (e.wind_cnt2 == 0 ? 1 : 0);
        e2 = e2->next_in_ael;
      }
    else
      while (e2 != &e)
      {
        if (GetPolyType(*e2) != pt && !IsOpen(*e2))
          e.wind_cnt2 += e2->wind_dx;
        e2 = e2->next_in_ael;
      }
  }


  void ClipperBase::SetWindCountForOpenPathEdge(Active& e)
  {
    Active* e2 = actives_;
    if (fillrule_ == FillRule::EvenOdd)
    {
      int cnt1 = 0, cnt2 = 0;
      while (e2 != &e)
      {
        if (GetPolyType(*e2) == PathType::Clip)
          cnt2++;
        else if (!IsOpen(*e2))
          cnt1++;
        e2 = e2->next_in_ael;
      }
      e.wind_cnt = (IsOdd(cnt1) ? 1 : 0);
      e.wind_cnt2 = (IsOdd(cnt2) ? 1 : 0);
    }
    else
    {
      while (e2 != &e)
      {
        if (GetPolyType(*e2) == PathType::Clip)
          e.wind_cnt2 += e2->wind_dx;
        else if (!IsOpen(*e2))
          e.wind_cnt += e2->wind_dx;
        e2 = e2->next_in_ael;
      }
    }
  }

  bool IsValidAelOrder(const Active& resident, const Active& newcomer)
  {
    if (newcomer.curr_x != resident.curr_x)
        return newcomer.curr_x > resident.curr_x;

    //get the turning direction  a1.top, a2.bot, a2.top
    int i = CrossProductSign(resident.top, newcomer.bot, newcomer.top);
    if (i != 0) return i < 0;

    //edges must be collinear to get here
    //for starting open paths, place them according to
    //the direction they're about to turn
    if (!IsMaxima(resident) && (resident.top.y > newcomer.top.y))
    {
      return (CrossProductSign(newcomer.bot, resident.top, NextVertex(resident)->pt) <= 0);
    }
    else if (!IsMaxima(newcomer) && (newcomer.top.y > resident.top.y))
    {
      return (CrossProductSign(newcomer.bot, newcomer.top, NextVertex(newcomer)->pt) >= 0);
    }

    int64_t y = newcomer.bot.y;
    bool newcomerIsLeft = newcomer.is_left_bound;

    if (resident.bot.y != y || resident.local_min->vertex->pt.y != y)
      return newcomer.is_left_bound;
    //resident must also have just been inserted
    else if (resident.is_left_bound != newcomerIsLeft)
      return newcomerIsLeft;
    else if (IsCollinear(PrevPrevVertex(resident)->pt,
      resident.bot, resident.top)) return true;
    else
      //compare turning direction of the alternate bound
      return (CrossProductSign(PrevPrevVertex(resident)->pt,
        newcomer.bot, PrevPrevVertex(newcomer)->pt) > 0) == newcomerIsLeft;
  }


  void ClipperBase::InsertLeftEdge(Active& e, Active* hint)
  {
    Active* e2;
    if (!actives_)
    {
      e.prev_in_ael = nullptr;
      e.next_in_ael = nullptr;
      actives_ = &e;
      ++active_count_;
    }
    else if (hint && e.curr_x > hint->curr_x)
    {
      e2 = hint;
      while (e2->next_in_ael && IsValidAelOrder(*e2->next_in_ael, e))
        e2 = e2->next_in_ael;
      if (e2->join_with == JoinWith::Right)
        e2 = e2->next_in_ael;
      if (!e2) return;
      e.next_in_ael = e2->next_in_ael;
      if (e2->next_in_ael) e2->next_in_ael->prev_in_ael = &e;
      e.prev_in_ael = e2;
      e2->next_in_ael = &e;
      ++active_count_;
    }
    else if (!IsValidAelOrder(*actives_, e))
    {
      e.prev_in_ael = nullptr;
      e.next_in_ael = actives_;
      actives_->prev_in_ael = &e;
      actives_ = &e;
      ++active_count_;
    }
    else
    {
      e2 = actives_;
      while (e2->next_in_ael && IsValidAelOrder(*e2->next_in_ael, e))
        e2 = e2->next_in_ael;
      if (e2->join_with == JoinWith::Right)
        e2 = e2->next_in_ael;
      if (!e2) return;
      e.next_in_ael = e2->next_in_ael;
      if (e2->next_in_ael) e2->next_in_ael->prev_in_ael = &e;
      e.prev_in_ael = e2;
      e2->next_in_ael = &e;
      ++active_count_;
    }
  }


  void InsertRightEdge(Active& e, Active& e2)
  {
    e2.next_in_ael = e.next_in_ael;
    if (e.next_in_ael) e.next_in_ael->prev_in_ael = &e2;
    e2.prev_in_ael = &e;
    e.next_in_ael = &e2;
  }


  void ClipperBase::InsertLocalMinimaIntoAEL(int64_t bot_y)
  {
    LocalMinima* local_minima;
    Active* left_bound, * right_bound;
    Active* insert_hint = nullptr;
    Active* open_wind_hint = nullptr;
    int open_hint_cnt1 = 0;
    int open_hint_cnt2 = 0;

    while (PopLocalMinima(bot_y, local_minima))
    {
      const PathType lm_polytype = local_minima->polytype;
      const bool lm_is_open = local_minima->is_open;
      if ((local_minima->vertex->flags & VertexFlags::OpenStart) != VertexFlags::Empty)
      {
        left_bound = nullptr;
      }
      else
      {
        left_bound = NewActive();
        ++side_active_[static_cast<int>(local_minima->polytype)];
        left_bound->bot = local_minima->vertex->pt;
        left_bound->curr_x = left_bound->bot.x;
        left_bound->wind_dx = -1;
        left_bound->vertex_top = local_minima->vertex->prev;
        left_bound->top = left_bound->vertex_top->pt;
        left_bound->local_min = local_minima;
        left_bound->polytype = lm_polytype;
        left_bound->is_open = lm_is_open;
        SetDx(*left_bound);
      }

      if ((local_minima->vertex->flags & VertexFlags::OpenEnd) != VertexFlags::Empty)
      {
        right_bound = nullptr;
      }
      else
      {
        right_bound = NewActive();
        ++side_active_[static_cast<int>(local_minima->polytype)];
        right_bound->bot = local_minima->vertex->pt;
        right_bound->curr_x = right_bound->bot.x;
        right_bound->wind_dx = 1;
        right_bound->vertex_top = local_minima->vertex->next;
        right_bound->top = right_bound->vertex_top->pt;
        right_bound->local_min = local_minima;
        right_bound->polytype = lm_polytype;
        right_bound->is_open = lm_is_open;
        SetDx(*right_bound);
      }

      if (left_bound && right_bound)
      {
        if (IsHorizontal(*left_bound))
        {
          if (IsHeadingRightHorz(*left_bound)) SwapActives(left_bound, right_bound);
        }
        else if (IsHorizontal(*right_bound))
        {
          if (IsHeadingLeftHorz(*right_bound)) SwapActives(left_bound, right_bound);
        }
        else if (left_bound->dx < right_bound->dx)
          SwapActives(left_bound, right_bound);
      }
      else if (!left_bound)
      {
        left_bound = right_bound;
        right_bound = nullptr;
      }

      bool contributing;
      left_bound->is_left_bound = true;
      const bool used_hint = insert_hint && left_bound->curr_x > insert_hint->curr_x;
      InsertLeftEdge(*left_bound, used_hint ? insert_hint : nullptr);

      if (lm_is_open)
      {
        if (used_hint && open_wind_hint == insert_hint)
        {
          Active* e2 = open_wind_hint;
          if (fillrule_ == FillRule::EvenOdd)
          {
            while (e2 != left_bound)
            {
              if (GetPolyType(*e2) == PathType::Clip)
                open_hint_cnt2++;
              else if (!IsOpen(*e2))
                open_hint_cnt1++;
              e2 = e2->next_in_ael;
            }
            left_bound->wind_cnt = (IsOdd(open_hint_cnt1) ? 1 : 0);
            left_bound->wind_cnt2 = (IsOdd(open_hint_cnt2) ? 1 : 0);
          }
          else
          {
            while (e2 != left_bound)
            {
              if (GetPolyType(*e2) == PathType::Clip)
                open_hint_cnt2 += e2->wind_dx;
              else if (!IsOpen(*e2))
                open_hint_cnt1 += e2->wind_dx;
              e2 = e2->next_in_ael;
            }
            left_bound->wind_cnt = open_hint_cnt1;
            left_bound->wind_cnt2 = open_hint_cnt2;
          }
          open_wind_hint = left_bound;
        }
        else
        {
          Active* e2 = actives_;
          open_hint_cnt1 = 0;
          open_hint_cnt2 = 0;
          if (fillrule_ == FillRule::EvenOdd)
          {
            while (e2 != left_bound)
            {
              if (GetPolyType(*e2) == PathType::Clip)
                open_hint_cnt2++;
              else if (!IsOpen(*e2))
                open_hint_cnt1++;
              e2 = e2->next_in_ael;
            }
            left_bound->wind_cnt = (IsOdd(open_hint_cnt1) ? 1 : 0);
            left_bound->wind_cnt2 = (IsOdd(open_hint_cnt2) ? 1 : 0);
          }
          else
          {
            while (e2 != left_bound)
            {
              if (GetPolyType(*e2) == PathType::Clip)
                open_hint_cnt2 += e2->wind_dx;
              else if (!IsOpen(*e2))
                open_hint_cnt1 += e2->wind_dx;
              e2 = e2->next_in_ael;
            }
            left_bound->wind_cnt = open_hint_cnt1;
            left_bound->wind_cnt2 = open_hint_cnt2;
          }
          open_wind_hint = left_bound;
        }
        contributing = IsContributingOpen(*left_bound);
      }
      else
      {
        open_wind_hint = nullptr;
        SetWindCountForClosedPathEdge(*left_bound);
        contributing = IsContributingClosed(*left_bound);
      }
      insert_hint = left_bound;

      if (right_bound)
      {
        right_bound->is_left_bound = false;
        right_bound->wind_cnt = left_bound->wind_cnt;
        right_bound->wind_cnt2 = left_bound->wind_cnt2;
        InsertRightEdge(*left_bound, *right_bound);
        ++active_count_;
        if (contributing)
        {
          AddLocalMinPoly(*left_bound, *right_bound, left_bound->bot, true);
          if (!IsHorizontal(*left_bound))
            CheckJoinLeft(*left_bound, left_bound->bot);
        }

        while (right_bound->next_in_ael &&
          IsValidAelOrder(*right_bound->next_in_ael, *right_bound))
        {
          IntersectEdges(*right_bound, *right_bound->next_in_ael, right_bound->bot);
          SwapPositionsInAEL(*right_bound, *right_bound->next_in_ael);
        }

        if (IsHorizontal(*right_bound))
          PushHorz(*right_bound);
        else
        {
          if (IsHotEdge(*right_bound))
            CheckJoinRight(*right_bound, right_bound->bot);
          InsertScanline(right_bound->top.y);
        }
      }
      else if (contributing)
      {
        StartOpenPath(*left_bound, left_bound->bot);
      }

      if (IsHorizontal(*left_bound))
        PushHorz(*left_bound);
      else
        InsertScanline(left_bound->top.y);
    }
  }


  inline void ClipperBase::PushHorz(Active& e)
  {
    e.next_in_sel = (sel_ ? sel_ : nullptr);
    sel_ = &e;
  }


  inline bool ClipperBase::PopHorz(Active*& e)
  {
    e = sel_;
    if (!e) return false;
    sel_ = sel_->next_in_sel;
    return true;
  }


  OutPt* ClipperBase::AddLocalMinPoly(Active& e1, Active& e2,
    const Point64& pt, bool is_new)
  {
    OutRec* outrec = NewOutRec();
    e1.outrec = outrec;
    e2.outrec = outrec;

    if (IsOpen(e1))
    {
      outrec->owner = nullptr;
      outrec->is_open = true;
      if (e1.wind_dx > 0)
        SetSides(*outrec, e1, e2);
      else
        SetSides(*outrec, e2, e1);
    }
    else
    {
      Active* prevHotEdge = GetPrevHotEdge(e1);
      //e.windDx is the winding direction of the **input** paths
      //and unrelated to the winding direction of output polygons.
      //Output orientation is determined by e.outrec.frontE which is
      //the ascending edge (see AddLocalMinPoly).
      if (prevHotEdge)
      {
        if (using_polytree_)
          SetOwner(outrec, prevHotEdge->outrec);
        if (OutrecIsAscending(prevHotEdge) == is_new)
          SetSides(*outrec, e2, e1);
        else
          SetSides(*outrec, e1, e2);
      }
      else
      {
        outrec->owner = nullptr;
        if (is_new)
          SetSides(*outrec, e1, e2);
        else
          SetSides(*outrec, e2, e1);
      }
    }

    OutPt* op = NewOutPt(pt, outrec);
    outrec->pts = op;
    return op;
  }


  OutPt* ClipperBase::AddLocalMaxPoly(Active& e1, Active& e2, const Point64& pt)
  {
    if (IsJoined(e1)) Split(e1, pt);
    if (IsJoined(e2)) Split(e2, pt);

    if (IsFront(e1) == IsFront(e2))
    {
      if (IsOpenEnd(e1))
        SwapFrontBackSides(*e1.outrec);
      else if (IsOpenEnd(e2))
        SwapFrontBackSides(*e2.outrec);
      else
      {
        succeeded_ = false;
        return nullptr;
      }
    }

    OutPt* result = AddOutPt(e1, pt);
    if (e1.outrec == e2.outrec)
    {
      OutRec& outrec = *e1.outrec;
      outrec.pts = result;

      if (using_polytree_)
      {
        Active* e = GetPrevHotEdge(e1);
        if (!e)
          outrec.owner = nullptr;
        else
          SetOwner(&outrec, e->outrec);
        // nb: outRec.owner here is likely NOT the real
        // owner but this will be checked in RecursiveCheckOwners()
      }

      UncoupleOutRec(e1);
      result = outrec.pts;
      if (outrec.owner && !outrec.owner->front_edge)
        outrec.owner = GetRealOutRec(outrec.owner);
    }
    //and to preserve the winding orientation of outrec ...
    else if (IsOpen(e1))
    {
      if (e1.wind_dx < 0)
        JoinOutrecPaths(e1, e2);
      else
        JoinOutrecPaths(e2, e1);
    }
    else if (e1.outrec->idx < e2.outrec->idx)
      JoinOutrecPaths(e1, e2);
    else
      JoinOutrecPaths(e2, e1);
    return result;
  }

  void ClipperBase::JoinOutrecPaths(Active& e1, Active& e2)
  {
    //join e2 outrec path onto e1 outrec path and then delete e2 outrec path
    //pointers. (NB Only very rarely do the joining ends share the same coords.)
    OutPt* p1_st = e1.outrec->pts;
    OutPt* p2_st = e2.outrec->pts;
    OutPt* p1_end = p1_st->next;
    OutPt* p2_end = p2_st->next;
    if (IsFront(e1))
    {
      p2_end->prev = p1_st;
      p1_st->next = p2_end;
      p2_st->next = p1_end;
      p1_end->prev = p2_st;
      e1.outrec->pts = p2_st;
      e1.outrec->front_edge = e2.outrec->front_edge;
      if (e1.outrec->front_edge)
        e1.outrec->front_edge->outrec = e1.outrec;
    }
    else
    {
      p1_end->prev = p2_st;
      p2_st->next = p1_end;
      p1_st->next = p2_end;
      p2_end->prev = p1_st;
      e1.outrec->back_edge = e2.outrec->back_edge;
      if (e1.outrec->back_edge)
        e1.outrec->back_edge->outrec = e1.outrec;
    }

    //after joining, the e2.OutRec must contains no vertices ...
    e2.outrec->front_edge = nullptr;
    e2.outrec->back_edge = nullptr;
    e2.outrec->pts = nullptr;

    if (IsOpenEnd(e1))
    {
      e2.outrec->pts = e1.outrec->pts;
      e1.outrec->pts = nullptr;
    }
    else
      SetOwner(e2.outrec, e1.outrec);

    //and e1 and e2 are maxima and are about to be dropped from the Actives list.
    e1.outrec = nullptr;
    e2.outrec = nullptr;
  }

  OutRec* ClipperBase::NewOutRec()
  {
    OutRec* result = ::new (outrec_nodes_.Take()) OutRec();
    result->idx = outrec_list_.size();
    outrec_list_.emplace_back(result);
    return result;
  }


  OutPt* ClipperBase::AddOutPt(const Active& e, const Point64& pt)
  {
    OutPt* new_op = nullptr;

    //Outrec.OutPts: a circular doubly-linked-list of POutPt where ...
    //op_front[.Prev]* ~~~> op_back & op_back == op_front.Next
    OutRec* outrec = e.outrec;
    bool to_front = IsFront(e);
    OutPt* op_front = outrec->pts;
    OutPt* op_back = op_front->next;

    if (to_front)
    {
      if (pt == op_front->pt)
        return op_front;
    }
    else if (pt == op_back->pt)
      return op_back;

    new_op = NewOutPt(pt, outrec);
    op_back->prev = new_op;
    new_op->prev = op_front;
    new_op->next = op_back;
    op_front->next = new_op;
    if (to_front) outrec->pts = new_op;
    return new_op;
  }

  inline bool MayBeCollinear(const Point64& pt1, const Point64& sharedPt, const Point64& pt2)
  {
    const uint64_t a = static_cast<uint64_t>(sharedPt.x) - static_cast<uint64_t>(pt1.x);
    const uint64_t b = static_cast<uint64_t>(pt2.y) - static_cast<uint64_t>(sharedPt.y);
    const uint64_t c = static_cast<uint64_t>(sharedPt.y) - static_cast<uint64_t>(pt1.y);
    const uint64_t d = static_cast<uint64_t>(pt2.x) - static_cast<uint64_t>(sharedPt.x);
    return a * b == c * d;
  }

  void ClipperBase::CleanCollinear(OutRec* outrec)
  {
    outrec = GetRealOutRec(outrec);
    if (!outrec || outrec->is_open) return;
    if (!IsValidClosedPath(outrec->pts))
    {
      DisposeOutPts(outrec);
      return;
    }

    OutPt* startOp = outrec->pts, * op2 = startOp;
    for (; ; )
    {
      if (!MayBeCollinear(op2->prev->pt, op2->pt, op2->next->pt))
      {
        op2 = op2->next;
        if (op2 == startOp) break;
        continue;
      }
      //NB if preserveCollinear == true, then only remove 180 deg. spikes
      if (IsCollinear(op2->prev->pt, op2->pt, op2->next->pt) &&
        (op2->pt == op2->prev->pt ||
          op2->pt == op2->next->pt || !preserve_collinear_ ||
          DotProduct(op2->prev->pt, op2->pt, op2->next->pt) < 0))
      {

        if (op2 == outrec->pts) outrec->pts = op2->prev;

        op2 = DisposeOutPt(op2);
        if (!IsValidClosedPath(op2))
        {
          DisposeOutPts(outrec);
          return;
        }
        startOp = op2;
        continue;
      }
      op2 = op2->next;
      if (op2 == startOp) break;
    }
    FixSelfIntersects(outrec);
  }

  static bool IsPlainPath(const Point64* points, size_t count, bool reverse)
  {
    for (size_t i = 0; i < count; ++i)
    {
      const Point64& pt1 = points[reverse ? i + 3 : i];
      const Point64& pt2 = points[reverse ? i + 2 : i + 1];
      const Point64& pt3 = points[reverse ? i + 1 : i + 2];
      const Point64& pt4 = points[reverse ? i : i + 3];
      if (MayBeCollinear(points[i], points[i + 1], points[i + 2])) return false;
      if (SegmentsIntersect(pt1, pt2, pt3, pt4)) return false;
    }
    return true;
  }

#ifdef CLIPPER2_LANES
  __attribute__((noinline)) static bool CrossesAhead(const Point64* at, bool reverse)
  {
    return reverse ? SegmentsIntersect(at[3], at[2], at[1], at[0]) : SegmentsIntersect(at[0], at[1], at[2], at[3]);
  }

  LANE_TARGET static bool IsPlainPathWide(const Point64* points, size_t count, bool reverse)
  {
    const __m512i even = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    const __m512i odd = _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15);
    const auto load = [points, even, odd](size_t i, __m512i& x, __m512i& y) LANE_TARGET {
      const __m512i low = _mm512_loadu_si512(points + i);
      const __m512i high = _mm512_loadu_si512(points + i + 4);
      x = _mm512_permutex2var_epi64(low, even, high);
      y = _mm512_permutex2var_epi64(low, odd, high);
    };
    __m512i x0, y0, x8, y8;
    load(0, x0, y0);
    for (size_t i = 0; i < count; i += 8, x0 = x8, y0 = y8)
    {
      load(i + 8, x8, y8);
      const __m512i xb = _mm512_alignr_epi64(x8, x0, 1), yb = _mm512_alignr_epi64(y8, y0, 1);
      const __m512i xc = _mm512_alignr_epi64(x8, x0, 2), yc = _mm512_alignr_epi64(y8, y0, 2);
      const __m512i xd = _mm512_alignr_epi64(x8, x0, 3), yd = _mm512_alignr_epi64(y8, y0, 3);
      const __mmask8 used = static_cast<__mmask8>(count - i >= 8 ? 0xff : (1u << (count - i)) - 1);
      const __mmask8 straight = _mm512_mask_cmpeq_epi64_mask(used,
        _mm512_mullo_epi64(_mm512_sub_epi64(xb, x0), _mm512_sub_epi64(yc, yb)),
        _mm512_mullo_epi64(_mm512_sub_epi64(yb, y0), _mm512_sub_epi64(xc, xb)));
      const __mmask8 apart =
        _mm512_cmplt_epi64_mask(_mm512_max_epi64(x0, xb), _mm512_min_epi64(xc, xd)) |
        _mm512_cmplt_epi64_mask(_mm512_max_epi64(xc, xd), _mm512_min_epi64(x0, xb)) |
        _mm512_cmplt_epi64_mask(_mm512_max_epi64(y0, yb), _mm512_min_epi64(yc, yd)) |
        _mm512_cmplt_epi64_mask(_mm512_max_epi64(yc, yd), _mm512_min_epi64(y0, yb));
      if (straight) return false;
      for (unsigned near = static_cast<uint8_t>(used & ~apart); near; near &= near - 1)
        if (CrossesAhead(points + i + __builtin_ctz(near), reverse)) return false;
    }
    return true;
  }
#endif

  size_t ClipperBase::FlattenPlain(const OutRec& outrec)
  {
    static constexpr size_t spare = 19;
    OutPt* ahead = reverse_solution_ ? outrec.pts : outrec.pts->next;
    OutPt* behind = reverse_solution_ ? ahead->next : ahead->prev;
    if (flat_points_.size() < 256) flat_points_.resize(256);
    size_t front = 0, back = flat_points_.size();
    for (; ; )
    {
      if (front + spare + 2 > back)
      {
        const size_t held = flat_points_.size() - back;
        flat_points_.resize(flat_points_.size() * 4);
        std::memmove(flat_points_.data() + flat_points_.size() - held, flat_points_.data() + back, held * sizeof(Point64));
        back = flat_points_.size() - held;
      }
      flat_points_[front++] = ahead->pt;
      if (ahead == behind) break;
      flat_points_[--back] = behind->pt;
      ahead = reverse_solution_ ? ahead->prev : ahead->next;
      if (ahead == behind) break;
      behind = reverse_solution_ ? behind->next : behind->prev;
    }
    Point64* const points = flat_points_.data();
    std::memmove(points + front, points + back, (flat_points_.size() - back) * sizeof(Point64));
    const size_t count = front + flat_points_.size() - back;
    if (count < 4) return 0;
    for (size_t i = 0; i < 3; ++i) points[count + i] = points[i];
#ifdef CLIPPER2_LANES
    if (use_lanes) return IsPlainPathWide(points, count, reverse_solution_) ? count : 0;
#endif
    return IsPlainPath(points, count, reverse_solution_) ? count : 0;
  }

  void ClipperBase::DoSplitOp (OutRec* outrec, OutPt* splitOp)
  {
    // splitOp.prev -> splitOp &&
    // splitOp.next -> splitOp.next.next are intersecting
    OutPt* prevOp = splitOp->prev;
    OutPt* nextNextOp = splitOp->next->next;
    outrec->pts = prevOp;

    Point64 ip;
    GetLineIntersectPt(prevOp->pt, splitOp->pt,
      splitOp->next->pt, nextNextOp->pt, ip);

#ifdef USINGZ
    if (zCallback_) zCallback_(prevOp->pt, splitOp->pt,
      splitOp->next->pt, nextNextOp->pt, ip);
#endif
    double area1 = Area(outrec->pts);
    double absArea1 = std::fabs(area1);
    if (absArea1 < 2)
    {
      DisposeOutPts(outrec);
      return;
    }

    double area2 = AreaTriangle(ip, splitOp->pt, splitOp->next->pt);
    double absArea2 = std::fabs(area2);

    // de-link splitOp and splitOp.next from the path
    // while inserting the intersection point
    if (ip == prevOp->pt || ip == nextNextOp->pt)
    {
      nextNextOp->prev = prevOp;
      prevOp->next = nextNextOp;
    }
    else
    {
      OutPt* newOp2 = NewOutPt(ip, prevOp->outrec);
      newOp2->prev = prevOp;
      newOp2->next = nextNextOp;
      nextNextOp->prev = newOp2;
      prevOp->next = newOp2;
    }

    // area1 is the path's area *before* splitting, whereas area2 is
    // the area of the triangle containing splitOp & splitOp.next.
    // So the only way for these areas to have the same sign is if
    // the split triangle is larger than the path containing prevOp or
    // if there's more than one self-intersection.
    if (absArea2 >= 1 &&
      (absArea2 > absArea1 || (area2 > 0) == (area1 > 0)))
    {
      OutRec* newOr = NewOutRec();
      newOr->owner = outrec->owner;

      splitOp->outrec = newOr;
      splitOp->next->outrec = newOr;
      OutPt* newOp = NewOutPt(ip, newOr);
      newOp->prev = splitOp->next;
      newOp->next = splitOp;
      newOr->pts = newOp;
      splitOp->prev = newOp;
      splitOp->next->next = newOp;

      if (using_polytree_)
      {
        if (Path2ContainsPath1(prevOp, newOp))
        {
          newOr->splits = new OutRecList();
          newOr->splits->emplace_back(outrec);
        }
        else
        {
          if (!outrec->splits) outrec->splits = new OutRecList();
          outrec->splits->emplace_back(newOr);
        }
      }
    }
    else
    {
      outpt_nodes_.Give(splitOp->next);
      outpt_nodes_.Give(splitOp);
    }
  }

  static OutPt* SkipDisjointEdges(OutPt* op, const OutPt* stop)
  {
    const Point64* pt1 = &op->prev->pt;
    const Point64* pt2 = &op->pt;
    OutPt* next = op->next;
    double dx1 = static_cast<double>(pt2->x - pt1->x);
    double dy1 = static_cast<double>(pt2->y - pt1->y);
    double dx2 = static_cast<double>(next->pt.x - pt2->x);
    double dy2 = static_cast<double>(next->pt.y - pt2->y);
    for (; ; )
    {
      const Point64& pt3 = next->pt;
      const Point64& pt4 = next->next->pt;
      const double dx3 = static_cast<double>(pt4.x - pt3.x);
      const double dy3 = static_cast<double>(pt4.y - pt3.y);
      const double cp = dy1 * dx3 - dy3 * dx1;
      const double t = static_cast<double>(pt1->x - pt3.x) * dy3 - static_cast<double>(pt1->y - pt3.y) * dx3;
      if ((cp > 0 && t > 0 && t < cp) || (cp < 0 && t < 0 && t > cp)) return op;
      op = next;
      if (op == stop) return nullptr;
      pt1 = pt2;
      pt2 = &op->pt;
      next = op->next;
      dx1 = dx2;
      dy1 = dy2;
      dx2 = dx3;
      dy2 = dy3;
    }
  }

  void ClipperBase::FixSelfIntersects(OutRec* outrec)
  {
    OutPt* op2 = outrec->pts;
    if (op2->prev == op2->next->next)
      return;
    for (; ; )
    {
      op2 = SkipDisjointEdges(op2, outrec->pts);
      if (!op2) break;
      if (SegmentsIntersect(op2->prev->pt,
        op2->pt, op2->next->pt, op2->next->next->pt))
      {
        if (SegmentsIntersect(op2->prev->pt,
          op2->pt, op2->next->next->pt, op2->next->next->next->pt))
        {
          op2 = DuplicateOp(op2, false);
          op2->pt = op2->next->next->next->pt;
          op2 = op2->next;
        }
        else
        {
          if (op2 == outrec->pts || op2->next == outrec->pts)
            outrec->pts = outrec->pts->prev;
          DoSplitOp(outrec, op2);
          if (!outrec->pts) break;
          op2 = outrec->pts;
          if (op2->prev == op2->next->next)
            break;
          continue;
        }
      }
      else
        op2 = op2->next;

      if (op2 == outrec->pts) break;
    }
  }


  inline void UpdateOutrecOwner(OutRec* outrec)
  {
    OutPt* opCurr = outrec->pts;
    for (; ; )
    {
      opCurr->outrec = outrec;
      opCurr = opCurr->next;
      if (opCurr == outrec->pts) return;
    }
  }


  OutPt* ClipperBase::StartOpenPath(Active& e, const Point64& pt)
  {
    OutRec* outrec = NewOutRec();
    outrec->is_open = true;

    if (e.wind_dx > 0)
    {
      outrec->front_edge = &e;
      outrec->back_edge = nullptr;
    }
    else
    {
      outrec->front_edge = nullptr;
      outrec->back_edge = &e;
    }

    e.outrec = outrec;

    OutPt* op = NewOutPt(pt, outrec);
    outrec->pts = op;
    return op;
  }

  inline void TrimHorz(Active& horzEdge, bool preserveCollinear)
  {
    bool wasTrimmed = false;
    Point64 pt = NextVertex(horzEdge)->pt;
    while (pt.y == horzEdge.top.y)
    {
      //always trim 180 deg. spikes (in closed paths)
      //but otherwise break if preserveCollinear = true
      if (preserveCollinear &&
        ((pt.x < horzEdge.top.x) != (horzEdge.bot.x < horzEdge.top.x)))
        break;

      horzEdge.vertex_top = NextVertex(horzEdge);
      horzEdge.top = pt;
      wasTrimmed = true;
      if (IsMaxima(horzEdge)) break;
      pt = NextVertex(horzEdge)->pt;
    }

    if (wasTrimmed) SetDx(horzEdge); // +/-infinity
  }


  inline void ClipperBase::UpdateEdgeIntoAEL(Active* e)
  {
    e->bot = e->top;
    e->vertex_top = NextVertex(*e);
    e->top = e->vertex_top->pt;
    e->curr_x = e->bot.x;

    const int64_t dy = e->top.y - e->bot.y;
    if (dy == 0)
    {
      e->dx = (e->top.x > e->bot.x) ? -std::numeric_limits<double>::max() : std::numeric_limits<double>::max();
      if (IsJoined(*e)) Split(*e, e->bot);
      if (!IsOpen(*e)) TrimHorz(*e, preserve_collinear_);
      return;
    }

    e->dx = static_cast<double>(e->top.x - e->bot.x) / static_cast<double>(dy);
    if (IsJoined(*e)) Split(*e, e->bot);

    InsertScanline(e->top.y);
    if (IsHotEdge(*e))
    {
      CheckJoinLeft(*e, e->bot);
      CheckJoinRight(*e, e->bot, true);
    }
  }

  Active* FindEdgeWithMatchingLocMin(Active* e)
  {
    Active* result = e->next_in_ael;
    while (result)
    {
      if (result->local_min == e->local_min) return result;
      else if (!IsHorizontal(*result) && e->bot != result->bot) result = nullptr;
      else result = result->next_in_ael;
    }
    result = e->prev_in_ael;
    while (result)
    {
      if (result->local_min == e->local_min) return result;
      else if (!IsHorizontal(*result) && e->bot != result->bot) return nullptr;
      else result = result->prev_in_ael;
    }
    return result;
  }


  void ClipperBase::IntersectEdges(Active& e1, Active& e2, const Point64& pt)
  {
    //MANAGE OPEN PATH INTERSECTIONS SEPARATELY ...
    if (has_open_paths_ && (IsOpen(e1) || IsOpen(e2)))
    {
      if (IsOpen(e1) && IsOpen(e2)) return;
      Active* edge_o, * edge_c;
      if (IsOpen(e1))
      {
        edge_o = &e1;
        edge_c = &e2;
      }
      else
      {
        edge_o = &e2;
        edge_c = &e1;
      }
      if (IsJoined(*edge_c)) Split(*edge_c, pt); // needed for safety

      if (abs(edge_c->wind_cnt) != 1) return;
      switch (cliptype_)
      {
      case ClipType::Union:
        if (!IsHotEdge(*edge_c)) return;
        break;
      default:
        if (edge_c->local_min->polytype == PathType::Subject)
          return;
      }

      switch (fillrule_)
      {
      case FillRule::Positive: 
        if (edge_c->wind_cnt != 1) return; 
        break;
      case FillRule::Negative: 
        if (edge_c->wind_cnt != -1) return; 
        break;
      default: 
        if (std::abs(edge_c->wind_cnt) != 1) return; 
      }

#ifdef USINGZ
      OutPt* resultOp;
#endif
      //toggle contribution ...
      if (IsHotEdge(*edge_o))
      {
#ifdef USINGZ
        resultOp = AddOutPt(*edge_o, pt);
#else
        AddOutPt(*edge_o, pt);
#endif
        if (IsFront(*edge_o)) edge_o->outrec->front_edge = nullptr;
        else edge_o->outrec->back_edge = nullptr;
        edge_o->outrec = nullptr;
      }

      //horizontal edges can pass under open paths at a LocMins
      else if (pt == edge_o->local_min->vertex->pt &&
        !IsOpenEnd(*edge_o->local_min->vertex))
      {
        //find the other side of the LocMin and
        //if it's 'hot' join up with it ...
        Active* e3 = FindEdgeWithMatchingLocMin(edge_o);
        if (e3 && IsHotEdge(*e3))
        {
          edge_o->outrec = e3->outrec;
          if (edge_o->wind_dx > 0)
            SetSides(*e3->outrec, *edge_o, *e3);
          else
            SetSides(*e3->outrec, *e3, *edge_o);
          return;
        }
        else
#ifdef USINGZ
          resultOp = StartOpenPath(*edge_o, pt);
#else
          StartOpenPath(*edge_o, pt);
#endif
      }
      else
#ifdef USINGZ
        resultOp = StartOpenPath(*edge_o, pt);
#else
        StartOpenPath(*edge_o, pt);
#endif

#ifdef USINGZ
      if (zCallback_) SetZ(*edge_o, *edge_c, resultOp->pt);
#endif
      return;
    } // end of an open path intersection

    //MANAGING CLOSED PATHS FROM HERE ON

    if (IsJoined(e1)) Split(e1, pt);
    if (IsJoined(e2)) Split(e2, pt);

    //UPDATE WINDING COUNTS...

    int old_e1_windcnt, old_e2_windcnt;
    if (e1.local_min->polytype == e2.local_min->polytype)
    {
      if (fillrule_ == FillRule::EvenOdd)
      {
        old_e1_windcnt = e1.wind_cnt;
        e1.wind_cnt = e2.wind_cnt;
        e2.wind_cnt = old_e1_windcnt;
      }
      else
      {
        if (e1.wind_cnt + e2.wind_dx == 0)
          e1.wind_cnt = -e1.wind_cnt;
        else
          e1.wind_cnt += e2.wind_dx;
        if (e2.wind_cnt - e1.wind_dx == 0)
          e2.wind_cnt = -e2.wind_cnt;
        else
          e2.wind_cnt -= e1.wind_dx;
      }
    }
    else
    {
      if (fillrule_ != FillRule::EvenOdd)
      {
        e1.wind_cnt2 += e2.wind_dx;
        e2.wind_cnt2 -= e1.wind_dx;
      }
      else
      {
        e1.wind_cnt2 = (e1.wind_cnt2 == 0 ? 1 : 0);
        e2.wind_cnt2 = (e2.wind_cnt2 == 0 ? 1 : 0);
      }
    }

    switch (fillrule_)
    {
    case FillRule::EvenOdd:
    case FillRule::NonZero:
      old_e1_windcnt = abs(e1.wind_cnt);
      old_e2_windcnt = abs(e2.wind_cnt);
      break;
    default:
      if (fillrule_ == fillpos)
      {
        old_e1_windcnt = e1.wind_cnt;
        old_e2_windcnt = e2.wind_cnt;
      }
      else
      {
        old_e1_windcnt = -e1.wind_cnt;
        old_e2_windcnt = -e2.wind_cnt;
      }
      break;
    }

    const bool e1_windcnt_in_01 = old_e1_windcnt == 0 || old_e1_windcnt == 1;
    const bool e2_windcnt_in_01 = old_e2_windcnt == 0 || old_e2_windcnt == 1;

    if ((!IsHotEdge(e1) && !e1_windcnt_in_01) || 
      (!IsHotEdge(e2) && !e2_windcnt_in_01))
        return;

    //NOW PROCESS THE INTERSECTION ...
#ifdef USINGZ
    OutPt* resultOp = nullptr;
#endif
    //if both edges are 'hot' ...
    if (IsHotEdge(e1) && IsHotEdge(e2))
    {
      if ((old_e1_windcnt != 0 && old_e1_windcnt != 1) || (old_e2_windcnt != 0 && old_e2_windcnt != 1) ||
        (e1.local_min->polytype != e2.local_min->polytype && cliptype_ != ClipType::Xor))
      {
#ifdef USINGZ
        resultOp = AddLocalMaxPoly(e1, e2, pt);
        if (zCallback_ && resultOp) SetZ(e1, e2, resultOp->pt);
#else
        AddLocalMaxPoly(e1, e2, pt);
#endif
      }
      else if (IsFront(e1) || (e1.outrec == e2.outrec))
      {
        //this 'else if' condition isn't strictly needed but
        //it's sensible to split polygons that only touch at
        //a common vertex (not at common edges).

#ifdef USINGZ
        resultOp = AddLocalMaxPoly(e1, e2, pt);
        OutPt* op2 = AddLocalMinPoly(e1, e2, pt);
        if (zCallback_ && resultOp) SetZ(e1, e2, resultOp->pt);
        if (zCallback_) SetZ(e1, e2, op2->pt);
#else
        AddLocalMaxPoly(e1, e2, pt);
        AddLocalMinPoly(e1, e2, pt);
#endif
      }
      else
      {
#ifdef USINGZ
        resultOp = AddOutPt(e1, pt);
        OutPt* op2 = AddOutPt(e2, pt);
        if (zCallback_)
        {
          SetZ(e1, e2, resultOp->pt);
          SetZ(e1, e2, op2->pt);
        }
#else
        AddOutPt(e1, pt);
        AddOutPt(e2, pt);
#endif
        SwapOutrecs(e1, e2);
      }
    }
    else if (IsHotEdge(e1))
    {
#ifdef USINGZ
      resultOp = AddOutPt(e1, pt);
      if (zCallback_) SetZ(e1, e2, resultOp->pt);
#else
      AddOutPt(e1, pt);
#endif
      SwapOutrecs(e1, e2);
    }
    else if (IsHotEdge(e2))
    {
#ifdef USINGZ
      resultOp = AddOutPt(e2, pt);
      if (zCallback_) SetZ(e1, e2, resultOp->pt);
#else
      AddOutPt(e2, pt);
#endif
      SwapOutrecs(e1, e2);
    }
    else
    {
      int64_t e1Wc2, e2Wc2;
      switch (fillrule_)
      {
      case FillRule::EvenOdd:
      case FillRule::NonZero:
        e1Wc2 = abs(e1.wind_cnt2);
        e2Wc2 = abs(e2.wind_cnt2);
        break;
      default:
        if (fillrule_ == fillpos)
        {
          e1Wc2 = e1.wind_cnt2;
          e2Wc2 = e2.wind_cnt2;
        }
        else
        {
          e1Wc2 = -e1.wind_cnt2;
          e2Wc2 = -e2.wind_cnt2;
        }
        break;
      }

      if (!IsSamePolyType(e1, e2))
      {
#ifdef USINGZ
        resultOp = AddLocalMinPoly(e1, e2, pt, false);
        if (zCallback_) SetZ(e1, e2, resultOp->pt);
#else
        AddLocalMinPoly(e1, e2, pt, false);
#endif
      }
      else if (old_e1_windcnt == 1 && old_e2_windcnt == 1)
      {
#ifdef USINGZ
        resultOp = nullptr;
#endif
        switch (cliptype_)
        {
        case ClipType::Union:
          if (e1Wc2 <= 0 && e2Wc2 <= 0)
#ifdef USINGZ
            resultOp = AddLocalMinPoly(e1, e2, pt, false);
#else
            AddLocalMinPoly(e1, e2, pt, false);
#endif
          break;
        case ClipType::Difference:
          if (((GetPolyType(e1) == PathType::Clip) && (e1Wc2 > 0) && (e2Wc2 > 0)) ||
            ((GetPolyType(e1) == PathType::Subject) && (e1Wc2 <= 0) && (e2Wc2 <= 0)))
          {
#ifdef USINGZ
            resultOp = AddLocalMinPoly(e1, e2, pt, false);
#else
            AddLocalMinPoly(e1, e2, pt, false);
#endif
          }
          break;
        case ClipType::Xor:
#ifdef USINGZ
          resultOp = AddLocalMinPoly(e1, e2, pt, false);
#else
          AddLocalMinPoly(e1, e2, pt, false);
#endif
          break;
        default:
          if (e1Wc2 > 0 && e2Wc2 > 0)
#ifdef USINGZ
            resultOp = AddLocalMinPoly(e1, e2, pt, false);
#else
            AddLocalMinPoly(e1, e2, pt, false);
#endif
          break;
        }
#ifdef USINGZ
        if (resultOp && zCallback_) SetZ(e1, e2, resultOp->pt);
#endif
      }
    }
  }

  inline void ClipperBase::DeleteFromAEL(Active& e)
  {
    Active* prev = e.prev_in_ael;
    Active* next = e.next_in_ael;
    if (!prev && !next && (&e != actives_)) return;
    if (prev)
      prev->next_in_ael = next;
    else
      actives_ = next;
    if (next) next->prev_in_ael = prev;
    --side_active_[static_cast<int>(e.polytype)];
    --active_count_;
    active_nodes_.Give(&e);
  }


#ifdef PANCAKE_X86_ASM
  static_assert(offsetof(Active, bot) == 0 && offsetof(Active, top) == 16 &&
                offsetof(Point64, x) == 0 && offsetof(Point64, y) == 8 &&
                offsetof(Active, curr_x) == 32 && offsetof(Active, dx) == 40 &&
                offsetof(Active, next_in_ael) == 48);
  extern "C" bool pancake_adjust_x(Active*, int64_t, Active**, size_t*);
  static const bool use_adjust_x = !std::getenv("PANCAKE_DISABLE_CLIPPER_ASM");
#endif

  bool ClipperBase::AdjustCurrX(const int64_t top_y)
  {
    if (ending_edges_.size() <= active_count_)
      ending_edges_.resize(2 * active_count_ + 16);
    Active** end_data = ending_edges_.data();
#ifdef PANCAKE_X86_ASM
    if (use_adjust_x)
      return pancake_adjust_x(actives_, top_y, end_data, &ending_count_);
#endif
    bool sorted = true;
    int64_t prev_x = std::numeric_limits<int64_t>::min();
    size_t count = 0;
    for (Active* e = actives_; e; )
    {
      Active* next = e->next_in_ael;
      const int64_t x = TopX(*e, top_y);
      e->curr_x = x;
      end_data[count] = e;
      count += (e->top.y == top_y);
      sorted &= (prev_x <= x);
      prev_x = x;
      e = next;
    }
    ending_count_ = count;
    return sorted;
  }

  bool ClipperBase::ExecuteInternal(ClipType ct, FillRule fillrule, bool use_polytrees)
  {
    cliptype_ = ct;
    fillrule_ = fillrule;
    using_polytree_ = use_polytrees;
#ifndef USINGZ
    if (SweepExecute(ct, fillrule, use_polytrees)) return succeeded_;
#endif
    Reset();
    int64_t y;
    if (ct == ClipType::NoClip || !PopScanline(y)) return true;
#ifdef CLIPPER2_LANES
    if (use_lanes) SweepLanes(y);
    else
#endif
    SweepBeams(y);
    if (succeeded_) ProcessHorzJoins();
    return succeeded_;
  }

  void ClipperBase::SweepBeams(int64_t y)
  {
    while (succeeded_)
    {
      if (current_locmin_iter_ != minima_list_.end() && (*current_locmin_iter_)->vertex->pt.y == y)
        InsertLocalMinimaIntoAEL(y);
      Active* e;
      while (PopHorz(e)) DoHorizontal(*e);
      if (horz_seg_list_.size() > 0)
      {
        ConvertHorzSegsToJoins();
        horz_seg_list_.clear();
      }
      bot_y_ = y;  // bot_y_ == bottom of scanbeam
      if (!PopScanline(y)) break;  // y new top of scanbeam
      DoIntersections(y);
      DoTopOfScanbeam(y);
      while (PopHorz(e)) DoHorizontal(*e);
    }
  }

#ifdef CLIPPER2_LANES
#define EACH(...) \
    { constexpr int v = 0; __VA_ARGS__ } \
    if constexpr (V > 1) { constexpr int v = 1; __VA_ARGS__ } \
    if constexpr (V > 2) { constexpr int v = 2; __VA_ARGS__ } \
    if constexpr (V > 3) { constexpr int v = 3; __VA_ARGS__ } \
    if constexpr (V > 4) { constexpr int v = 4; __VA_ARGS__ } \
    if constexpr (V > 5) { constexpr int v = 5; __VA_ARGS__ } \
    if constexpr (V > 6) { constexpr int v = 6; __VA_ARGS__ } \
    if constexpr (V > 7) { constexpr int v = 7; __VA_ARGS__ }

  static constexpr int64_t no_beam = std::numeric_limits<int64_t>::min();
  static constexpr int64_t far_right = std::numeric_limits<int64_t>::max();

  static_assert(offsetof(Vertex, prev) == offsetof(Vertex, next) + sizeof(Vertex*));
  static inline Vertex* Follow(const Vertex* vertex, int wind_dx)
  {
    const size_t link = offsetof(Vertex, next) + (static_cast<unsigned>(wind_dx) >> 31) * sizeof(Vertex*);
    return *reinterpret_cast<Vertex* const*>(reinterpret_cast<const char*>(vertex) + link);
  }

  struct alignas(64) LaneBits {
    static constexpr size_t limit = 512, none = limit;
    uint64_t words[limit / 64] = {};

    bool Test(size_t i) const { return words[i / 64] >> (i % 64) & 1; }
    void Assign(size_t i, bool value)
    {
      uint64_t& word = words[i / 64];
      word = (word & ~(uint64_t(1) << (i % 64))) | static_cast<uint64_t>(value) << (i % 64);
    }
    uint8_t* Bytes() { return reinterpret_cast<uint8_t*>(words); }
    const uint8_t* Bytes() const { return reinterpret_cast<const uint8_t*>(words); }
    size_t First(size_t count, size_t from = 0) const
    {
      for (size_t k = from / 64; 64 * k < count; ++k)
      {
        const uint64_t word = k == from / 64 ? words[k] >> (from % 64) << (from % 64) : words[k];
        if (word) return 64 * k + static_cast<size_t>(__builtin_ctzll(word));
      }
      return none;
    }
    void Open(size_t at, size_t count, bool first, bool second)
    {
      const size_t home = at / 64;
      const uint64_t kept = (uint64_t(1) << (at % 64)) - 1;
      for (size_t k = (count + 1) / 64; k > home; --k)
        words[k] = words[k] << 2 | (k - 1 == home ? words[home] & ~kept : words[k - 1]) >> 62;
      words[home] = (words[home] & kept) | (words[home] & ~kept) << 2;
      Assign(at, first);
      Assign(at + 1, second);
    }
    void Close(size_t at, size_t count)
    {
      const size_t home = at / 64, last = (count - 1) / 64;
      const uint64_t kept = (uint64_t(1) << (at % 64)) - 1;
      words[home] = (words[home] & kept) | ((words[home] >> 2 | (home < last ? words[home + 1] << 62 : 0)) & ~kept);
      for (size_t k = home + 1; k <= last; ++k)
        words[k] = words[k] >> 2 | (k < last ? words[k + 1] << 62 : 0);
    }
  };

  struct alignas(64) ClipperBase::Lanes {
    enum Field { TopX, TopY, BotX, BotY, NextY, X, Dx, Edge, Fields };
    static constexpr size_t limit = LaneBits::limit;
    int64_t fields[Fields][limit];
    LaneBits hot, rough, joined, ending;
    size_t count, crossings;
    int64_t level;
    size_t lane;

    static size_t WidthOf(size_t count) { return count <= 32 || count > 64 ? (count + 7) & ~size_t(7) : count <= 48 ? 48 : 64; }
    int64_t& x(size_t i) { return fields[X][i]; }
    Active* edge(size_t i) const { return reinterpret_cast<Active*>(fields[Edge][i]); }

    static bool Read(int64_t (&values)[Fields], const Active& e, const int64_t y)
    {
      const Vertex* const next = Follow(e.vertex_top, e.wind_dx);
      values[TopX] = e.top.x;
      values[TopY] = e.top.y < y ? e.top.y : no_beam;
      values[BotX] = e.bot.x;
      values[BotY] = e.bot.y;
      values[NextY] = next->pt.y;
      values[X] = e.curr_x;
      const double dx = e.top.x == e.bot.x ? 0.0 : e.dx;
      std::memcpy(&values[Dx], &dx, sizeof(double));
      values[Edge] = reinterpret_cast<int64_t>(&e);
      return IsMaxima(e) || next->pt.y == e.top.y;
    }

    LANE_TARGET void Blank(size_t from, size_t to)
    {
      for (size_t i = from; i < to; i += 8)
      {
        const __mmask8 mask = static_cast<__mmask8>(0xff << (i % 8));
        const size_t base = i & ~size_t(7);
        const auto fill = [&](Field field, int64_t value) LANE_TARGET {
          _mm512_mask_store_epi64(fields[field] + base, mask, _mm512_set1_epi64(value));
        };
        fill(TopX, far_right);
        fill(BotX, far_right);
        fill(TopY, no_beam);
        fill(BotY, no_beam);
        fill(NextY, no_beam);
        fill(Dx, 0);
        i = base;
      }
    }

    struct alignas(64) Orders {
      int64_t open[8][8] = {}, close[8][8] = {}, swap[8][8] = {};
      constexpr Orders()
      {
        for (int at = 0; at < 8; ++at)
          for (int i = 0; i < 8; ++i)
          {
            open[at][i] = i < at ? i : i < at + 2 ? 8 + i - at : i - 2;
            close[at][i] = i < at ? i : i + 2;
            swap[at][i] = i == at ? i + 1 : i == at + 1 ? i - 1 : i;
          }
      }
    };
    static const Orders orders;

    LANE_TARGET void Open(size_t at, const Active& left, const Active& right, const int64_t y)
    {
      int64_t first[Fields], second[Fields];
      rough.Open(at, count, Read(first, left, y), Read(second, right, y));
      hot.Open(at, count, false, false);
      joined.Open(at, count, false, false);
      const size_t before = WidthOf(count), width = WidthOf(count + 2);
      if (width > before) Blank(before, width);
      const size_t home = at / 8, place = at % 8;
      const __m512i order = _mm512_load_si512(orders.open[place]);
      for (int field = 0; field < Fields; ++field)
      {
        int64_t* const values = fields[field];
        for (size_t v = width / 8; v-- > home + 1; )
        {
          __m512i moved = _mm512_alignr_epi64(_mm512_load_si512(values + 8 * v), _mm512_load_si512(values + 8 * v - 8), 6);
          if (v == home + 1 && place == 7) moved = _mm512_mask_set1_epi64(moved, 1, second[field]);
          _mm512_store_si512(values + 8 * v, moved);
        }
        const __m512i added = _mm512_castsi128_si512(_mm_set_epi64x(second[field], first[field]));
        _mm512_store_si512(values + 8 * home, _mm512_permutex2var_epi64(_mm512_load_si512(values + 8 * home), order, added));
      }
      count += 2;
    }

    LANE_TARGET void Close(size_t at)
    {
      const size_t last = WidthOf(count) / 8 - 1, home = at / 8;
      const __m512i order = _mm512_load_si512(orders.close[at % 8]);
      static constexpr int64_t blank[Fields] = { far_right, no_beam, far_right, no_beam, no_beam, far_right, 0, 0 };
      for (int field = 0; field < Fields; ++field)
      {
        int64_t* const values = fields[field];
        __m512i here = _mm512_load_si512(values + 8 * home);
        __m512i above = home < last ? _mm512_load_si512(values + 8 * home + 8) : _mm512_set1_epi64(blank[field]);
        _mm512_store_si512(values + 8 * home, _mm512_permutex2var_epi64(here, order, above));
        for (size_t v = home + 1; v <= last; ++v)
        {
          here = above;
          above = v < last ? _mm512_load_si512(values + 8 * v + 8) : _mm512_set1_epi64(blank[field]);
          _mm512_store_si512(values + 8 * v, _mm512_alignr_epi64(above, here, 2));
        }
      }
      hot.Close(at, count);
      rough.Close(at, count);
      joined.Close(at, count);
      count -= 2;
    }

    LANE_TARGET void Swap(size_t i)
    {
      const bool left_rough = rough.Test(i);
      rough.Assign(i, rough.Test(i + 1));
      rough.Assign(i + 1, left_rough);
      const size_t base = i & ~size_t(7);
      if (i % 8 < 7)
      {
        const __m512i order = _mm512_load_si512(orders.swap[i % 8]);
        for (int field = 0; field < Fields; ++field)
          _mm512_store_si512(fields[field] + base, _mm512_permutexvar_epi64(order, _mm512_load_si512(fields[field] + base)));
      }
      else
        for (int field = 0; field < Fields; ++field)
        {
          const __m512i here = _mm512_load_si512(fields[field] + base);
          const __m512i above = _mm512_load_si512(fields[field] + base + 8);
          _mm512_store_si512(fields[field] + base, _mm512_mask_mov_epi64(here, 0x80, _mm512_alignr_epi64(above, here, 1)));
          _mm512_store_si512(fields[field] + base + 8, _mm512_mask_mov_epi64(above, 0x01, _mm512_alignr_epi64(above, here, 7)));
        }
    }

    LANE_TARGET size_t LeftOf(const int64_t x) const
    {
      size_t found = 0;
      const __m512i limit_x = _mm512_set1_epi64(x);
      for (size_t i = 0; i < count; i += 8)
      {
        const __mmask8 used = static_cast<__mmask8>(count - i >= 8 ? 0xff : (1u << (count - i)) - 1);
        const int less = __builtin_popcount(_mm512_mask_cmplt_epi64_mask(used, _mm512_load_si512(fields[X] + i), limit_x));
        found += static_cast<size_t>(less);
        if (less < 8) break;
      }
      return found;
    }
  };

  constexpr ClipperBase::Lanes::Orders ClipperBase::Lanes::orders;

  void ClipperBase::MarkLanes(Lanes& lanes, size_t from, size_t to)
  {
    for (size_t i = from; i < std::min(to, lanes.count); ++i)
    {
      const Active& e = *lanes.edge(i);
      lanes.hot.Assign(i, IsHotEdge(e));
      lanes.joined.Assign(i, IsJoined(e));
    }
  }

  void ClipperBase::LoadLanes(Lanes& lanes, const int64_t y) const
  {
    size_t i = 0;
    int64_t values[Lanes::Fields];
    lanes.hot = lanes.rough = lanes.joined = LaneBits();
    for (Active* e = actives_; e; e = e->next_in_ael, ++i)
    {
      lanes.rough.words[i / 64] |= static_cast<uint64_t>(Lanes::Read(values, *e, y)) << (i % 64);
      lanes.hot.words[i / 64] |= static_cast<uint64_t>(IsHotEdge(*e)) << (i % 64);
      lanes.joined.words[i / 64] |= static_cast<uint64_t>(IsJoined(*e)) << (i % 64);
      for (int field = 0; field < Lanes::Fields; ++field) lanes.fields[field][i] = values[field];
    }
    lanes.count = i;
    if (i < Lanes::WidthOf(i)) lanes.Blank(i, Lanes::WidthOf(i));
  }

  struct LaneStep {
    Point64 pt, top;
    int64_t after_y;
    double slope;
    bool rough;
  };

  static inline LaneStep Advance(Active& e)
  {
    Vertex* const vertex = Follow(e.vertex_top, e.wind_dx);
    const Vertex* const after = Follow(vertex, e.wind_dx);
    LaneStep step;
    step.pt = e.top;
    step.top = vertex->pt;
    step.after_y = after->pt.y;
    step.slope = static_cast<double>(step.top.x - step.pt.x) / static_cast<double>(step.top.y - step.pt.y);
    step.rough = IsMaxima(*vertex) || step.after_y == step.top.y;
    e.bot = step.pt;
    e.vertex_top = vertex;
    e.top = step.top;
    e.dx = step.slope;
    return step;
  }

  static inline char* Extend(Active& e, const Point64& pt, char* node)
  {
    OutRec* const outrec = e.outrec;
    OutPt* const front = outrec->pts;
    OutPt* const back = front->next;
    const bool to_front = &e == outrec->front_edge;
    if (pt == (to_front ? front : back)->pt) return node;
    OutPt* const added = ::new (static_cast<void*>(node)) OutPt(pt, outrec);
    back->prev = added;
    added->prev = front;
    added->next = back;
    front->next = added;
    outrec->pts = to_front ? added : front;
    return node + sizeof(OutPt);
  }

  template <int V>
  LANE_TARGET ClipperBase::Halt ClipperBase::RunLanes(Lanes& lanes, int64_t& y, const int64_t stop)
  {
    __m512i top_x[V], top_y[V], bot_x[V], bot_y[V], next_y[V], x[V];
    __m512d dx[V];
    EACH(
      top_x[v] = _mm512_load_si512(lanes.fields[Lanes::TopX] + 8 * v);
      top_y[v] = _mm512_load_si512(lanes.fields[Lanes::TopY] + 8 * v);
      bot_x[v] = _mm512_load_si512(lanes.fields[Lanes::BotX] + 8 * v);
      bot_y[v] = _mm512_load_si512(lanes.fields[Lanes::BotY] + 8 * v);
      next_y[v] = _mm512_load_si512(lanes.fields[Lanes::NextY] + 8 * v);
      dx[v] = _mm512_load_pd(lanes.fields[Lanes::Dx] + 8 * v);
    )
    const __m512i beyond = _mm512_set1_epi64(far_right);
    const __m512i last = _mm512_set1_epi64(stop);
    const uint64_t hot = lanes.hot.words[0];
    const uint64_t joined = lanes.joined.words[0];
    uint64_t rough = lanes.rough.words[0];
    char* node = outpt_nodes_.Next();
    char* const node_end = outpt_nodes_.End();
    int64_t level = 0, below = y;
    uint64_t ending = 0;
    Halt halt;

    for (; ; )
    {
      __m512i highest = last;
      EACH(highest = _mm512_max_epi64(highest, top_y[v]);)
      const __m256i high4 = _mm256_max_epi64(_mm512_castsi512_si256(highest), _mm512_extracti64x4_epi64(highest, 1));
      __m128i high2 = _mm_max_epi64(_mm256_castsi256_si128(high4), _mm256_extracti128_si256(high4, 1));
      high2 = _mm_max_epi64(high2, _mm_unpackhi_epi64(high2, high2));
      const __m512i levels = _mm512_broadcastq_epi64(high2);
      level = _mm_cvtsi128_si64(high2);

      __mmask8 ends[V];
      uint64_t crossed = 0, tied = 0;
      ending = 0;
      EACH(
        ends[v] = _mm512_cmpeq_epi64_mask(top_y[v], levels);
        const __m512d rise = _mm512_cvtepi64_pd(_mm512_sub_epi64(levels, bot_y[v]));
        const __m512i sloped = _mm512_add_epi64(bot_x[v], _mm512_cvtpd_epi64(_mm512_mul_pd(rise, dx[v])));
        x[v] = _mm512_mask_mov_epi64(sloped, ends[v], top_x[v]);
        ending |= static_cast<uint64_t>(ends[v]) << (8 * v);
      )
      EACH(
        const __m512i right = _mm512_alignr_epi64(v + 1 < V ? x[v + 1 < V ? v + 1 : 0] : beyond, x[v], 1);
        crossed |= static_cast<uint64_t>(_mm512_cmpgt_epi64_mask(x[v], right)) << (8 * v);
        tied |= static_cast<uint64_t>(_mm512_cmpeq_epi64_mask(x[v], right)) << (8 * v);
      )
      if (__builtin_expect(level == no_beam, 0)) { halt = Halt::Empty; break; }
      if (__builtin_expect(crossed != 0, 0)) 
      {
        ending = crossed;
        lanes.crossings = static_cast<size_t>(__builtin_popcountll(crossed));
        halt = Halt::Crossed;
        break;
      }
      if (__builtin_expect((ending & (rough | joined)) != 0, 0)) { halt = Halt::Rough; break; }
      if (__builtin_expect(node_end - node < static_cast<ptrdiff_t>(8 * V * sizeof(OutPt)), 0)) { halt = Halt::Full; break; }

      EACH(
        bot_x[v] = _mm512_mask_mov_epi64(bot_x[v], ends[v], top_x[v]);
        bot_y[v] = _mm512_mask_mov_epi64(bot_y[v], ends[v], levels);
        top_y[v] = _mm512_mask_mov_epi64(top_y[v], ends[v], next_y[v]);
      )
      const uint64_t beside = tied << 1 & hot & hot << 1;
      below = level;
      while (ending)
      {
        const size_t lane = static_cast<size_t>(__builtin_ctzll(ending));
        const uint64_t bit = ending & (0 - ending);
        ending &= ending - 1;
        Active& e = *lanes.edge(lane);
        const LaneStep step = Advance(e);
        rough = (rough & ~bit) | (step.rough ? bit : 0);
        const __m512i new_x = _mm512_set1_epi64(step.top.x);
        const __m512i new_next = _mm512_set1_epi64(step.after_y);
        const __m512d new_dx = _mm512_set1_pd(step.slope);
        EACH(
          const __mmask8 mine = static_cast<__mmask8>(bit >> (8 * v));
          top_x[v] = _mm512_mask_mov_epi64(top_x[v], mine, new_x);
          next_y[v] = _mm512_mask_mov_epi64(next_y[v], mine, new_next);
          dx[v] = _mm512_mask_mov_pd(dx[v], mine, new_dx);
        )
        if (!(hot & bit)) continue;
        node = Extend(e, step.pt, node);
        if (((beside & bit) && MayBeCollinear(step.top, step.pt, lanes.edge(lane - 1)->top)) ||
          ((hot >> 1 & bit) && MayBeCollinear(step.top, step.pt, lanes.edge(lane + 1)->top)))
        {
          lanes.lane = lane;
          halt = Halt::Joining;
          goto leave;
        }
      }
      if (level == stop) { halt = Halt::AtStop; break; }
    }
  leave:
    EACH(
      _mm512_store_si512(lanes.fields[Lanes::TopX] + 8 * v, top_x[v]);
      _mm512_store_si512(lanes.fields[Lanes::TopY] + 8 * v, top_y[v]);
      _mm512_store_si512(lanes.fields[Lanes::BotX] + 8 * v, bot_x[v]);
      _mm512_store_si512(lanes.fields[Lanes::BotY] + 8 * v, bot_y[v]);
      _mm512_store_si512(lanes.fields[Lanes::NextY] + 8 * v, next_y[v]);
      _mm512_store_si512(lanes.fields[Lanes::X] + 8 * v, x[v]);
      _mm512_store_pd(lanes.fields[Lanes::Dx] + 8 * v, dx[v]);
    )
    outpt_nodes_.Advance(node);
    lanes.ending = LaneBits();
    lanes.ending.words[0] = ending;
    lanes.rough.words[0] = rough;
    lanes.level = level;
    bot_y_ = below;
    y = below;
    return halt;
  }

  LANE_TARGET ClipperBase::Halt ClipperBase::RunWide(Lanes& lanes, int64_t& y, const int64_t stop)
  {
    const size_t vectors = Lanes::WidthOf(lanes.count) / 8;
    auto& fields = lanes.fields;
    const uint8_t* const joined = lanes.joined.Bytes();
    uint8_t* const rough = lanes.rough.Bytes();
    const auto load = [&fields](Lanes::Field field, size_t v) LANE_TARGET { return _mm512_load_si512(fields[field] + 8 * v); };
    const auto store = [&fields](Lanes::Field field, size_t v, __m512i value) LANE_TARGET { _mm512_store_si512(fields[field] + 8 * v, value); };
    char* node = outpt_nodes_.Next();
    char* const node_end = outpt_nodes_.End();
    Halt halt = Halt::AtStop;
    do
    {
      __m512i highest = _mm512_set1_epi64(stop);
      for (size_t v = 0; v < vectors; ++v) highest = _mm512_max_epi64(highest, load(Lanes::TopY, v));
      const int64_t level = _mm512_reduce_max_epi64(highest);
      const __m512i levels = _mm512_set1_epi64(level);
      lanes.level = level;
      if (level == no_beam) { halt = Halt::Empty; break; }

      LaneBits crossed, tied;
      lanes.ending = LaneBits();
      uint8_t* const ending = lanes.ending.Bytes();
      unsigned any_rough = 0, ends_count = 0;
      lanes.crossings = 0;
      __m512i left = _mm512_undefined_epi32();
      for (size_t v = 0; v <= vectors; ++v)
      {
        __m512i x = _mm512_set1_epi64(far_right);
        if (v < vectors)
        {
          const __mmask8 ends = _mm512_cmpeq_epi64_mask(load(Lanes::TopY, v), levels);
          const __m512d rise = _mm512_cvtepi64_pd(_mm512_sub_epi64(levels, load(Lanes::BotY, v)));
          const __m512i sloped = _mm512_add_epi64(load(Lanes::BotX, v), _mm512_cvtpd_epi64(_mm512_mul_pd(rise, _mm512_castsi512_pd(load(Lanes::Dx, v)))));
          x = _mm512_mask_mov_epi64(sloped, ends, load(Lanes::TopX, v));
          store(Lanes::X, v, x);
          ending[v] = ends;
          any_rough |= ends & (rough[v] | joined[v]);
          ends_count += static_cast<unsigned>(__builtin_popcount(ends));
        }
        if (v > 0)
        {
          const __m512i right = _mm512_alignr_epi64(x, left, 1);
          const __mmask8 falls = _mm512_cmpgt_epi64_mask(left, right);
          crossed.Bytes()[v - 1] = falls;
          lanes.crossings += static_cast<size_t>(__builtin_popcount(falls));
          tied.Bytes()[v - 1] = _mm512_cmpeq_epi64_mask(left, right);
        }
        left = x;
      }
      if (lanes.crossings) { lanes.ending = crossed; halt = Halt::Crossed; break; }
      if (any_rough) { halt = Halt::Rough; break; }
      if (static_cast<size_t>(node_end - node) < ends_count * sizeof(OutPt)) { halt = Halt::Full; break; }

      for (size_t v = 0; v < vectors; ++v)
        if (const __mmask8 ends = ending[v])
        {
          store(Lanes::BotX, v, _mm512_mask_mov_epi64(load(Lanes::BotX, v), ends, load(Lanes::TopX, v)));
          store(Lanes::BotY, v, _mm512_mask_mov_epi64(load(Lanes::BotY, v), ends, levels));
          store(Lanes::TopY, v, _mm512_mask_mov_epi64(load(Lanes::TopY, v), ends, load(Lanes::NextY, v)));
        }
      y = level;
      for (size_t lane = lanes.ending.First(lanes.count); lane != LaneBits::none; lane = lanes.ending.First(lanes.count, lane))
      {
        lanes.ending.Assign(lane, false);
        Active& e = *lanes.edge(lane);
        const LaneStep step = Advance(e);
        lanes.rough.Assign(lane, step.rough);
        const size_t v = lane / 8;
        const __mmask8 mine = static_cast<__mmask8>(1u << (lane % 8));
        store(Lanes::TopX, v, _mm512_mask_set1_epi64(load(Lanes::TopX, v), mine, step.top.x));
        store(Lanes::NextY, v, _mm512_mask_set1_epi64(load(Lanes::NextY, v), mine, step.after_y));
        store(Lanes::Dx, v, _mm512_castpd_si512(_mm512_mask_mov_pd(_mm512_castsi512_pd(load(Lanes::Dx, v)), mine, _mm512_set1_pd(step.slope))));
        if (!lanes.hot.Test(lane)) continue;
        node = Extend(e, step.pt, node);
        if ((lane > 0 && tied.Test(lane - 1) && lanes.hot.Test(lane - 1) && MayBeCollinear(step.top, step.pt, lanes.edge(lane - 1)->top)) ||
          (lane + 1 < lanes.count && lanes.hot.Test(lane + 1) && MayBeCollinear(step.top, step.pt, lanes.edge(lane + 1)->top)))
        {
          lanes.lane = lane;
          halt = Halt::Joining;
          break;
        }
      }
    } while (halt == Halt::AtStop && y != stop);
    outpt_nodes_.Advance(node);
    bot_y_ = y;
    return halt;
  }

  ClipperBase::Halt ClipperBase::RunBeams(Lanes& lanes, int64_t& y, const int64_t stop)
  {
    if (lanes.count <= 8) return RunLanes<1>(lanes, y, stop);
    if (lanes.count <= 16) return RunLanes<2>(lanes, y, stop);
    if (lanes.count <= 24) return RunLanes<3>(lanes, y, stop);
    if (lanes.count <= 32) return RunLanes<4>(lanes, y, stop);
    if (lanes.count <= 48) return RunLanes<6>(lanes, y, stop);
    if (lanes.count <= 64) return RunLanes<8>(lanes, y, stop);
    return RunWide(lanes, y, stop);
  }

  bool ClipperBase::CrossLanes(Lanes& lanes)
  {
    const LaneBits crossed = lanes.ending;
    int64_t* const x = lanes.fields[Lanes::X];
    if (lanes.crossings == 1)
    {
      const size_t i = crossed.First(lanes.count);
      if ((i > 0 && x[i - 1] > x[i + 1]) || (i + 2 < lanes.count && x[i] > x[i + 2])) return false;
      Active& left = *lanes.edge(i);
      Active& right = *lanes.edge(i + 1);
      const size_t changes = join_changes_;
      AddNewIntersectNode(left, right, lanes.level, x[i]);
      ApplyIntersectNode(intersect_nodes_.front());
      intersect_nodes_.clear();
      lanes.Swap(i);
      if (join_changes_ != changes) MarkLanes(lanes, i > 1 ? i - 2 : 0, i + 4);
      else
      {
        lanes.hot.Assign(i, IsHotEdge(right));
        lanes.hot.Assign(i + 1, IsHotEdge(left));
      }
      return true;
    }
    const auto after = [x, &crossed](size_t i) {
      return x[crossed.Test(i) ? i + 1 : i > 0 && crossed.Test(i - 1) ? i - 1 : i];
    };
    size_t widths = 0;
    for (size_t i = crossed.First(lanes.count); i != LaneBits::none; i = crossed.First(lanes.count, i + 2))
    {
      if (crossed.Test(i + 1)) return false;
      if ((i > 0 && after(i - 1) > x[i + 1]) || (i + 2 < lanes.count && x[i] > after(i + 2))) return false;
      widths |= (i + 1) & (0 - (i + 1));
    }
    for (; widths; widths &= widths - 1)
    {
      const size_t width = widths & (0 - widths);
      for (size_t i = crossed.First(lanes.count); i != LaneBits::none; i = crossed.First(lanes.count, i + 2))
        if (((i + 1) & (0 - (i + 1))) == width)
          AddNewIntersectNode(*lanes.edge(i), *lanes.edge(i + 1), lanes.level, x[i]);
    }
    ProcessIntersectList();
    intersect_nodes_.clear();
    for (size_t i = crossed.First(lanes.count); i != LaneBits::none; i = crossed.First(lanes.count, i + 2))
      lanes.Swap(i);
    for (size_t i = crossed.First(lanes.count); i != LaneBits::none; i = crossed.First(lanes.count, i + 2))
      MarkLanes(lanes, i > 1 ? i - 2 : 0, i + 4);
    return true;
  }

  void ClipperBase::SortLanes(Lanes& lanes)
  {
    const size_t count = lanes.count;
    if (beam_x_.size() < 2 * count)
    {
      beam_x_.resize(4 * count);
      beam_edges_.resize(4 * count);
    }
    int64_t* const xs = beam_x_.data();
    Active** const edges = beam_edges_.data();
    std::memcpy(xs, lanes.fields[Lanes::X], count * sizeof(int64_t));
    std::memcpy(edges, lanes.fields[Lanes::Edge], count * sizeof(Active*));
    const size_t changes = join_changes_;
    SortBeam(count, lanes.level);
    ProcessIntersectList();
    intersect_nodes_.clear();

    size_t from = 0, to = count;
    while (edges[from] == lanes.edge(from)) ++from;
    while (edges[to - 1] == lanes.edge(to - 1)) --to;
    int64_t values[Lanes::Fields];
    for (size_t i = from; i < to; ++i)
    {
      edges[i]->curr_x = xs[i];
      lanes.rough.Assign(i, Lanes::Read(values, *edges[i], bot_y_));
      lanes.hot.Assign(i, IsHotEdge(*edges[i]));
      for (int field = 0; field < Lanes::Fields; ++field) lanes.fields[field][i] = values[field];
    }
    if (join_changes_ != changes) MarkLanes(lanes, from > 1 ? from - 2 : 0, to + 2);
  }

  void ClipperBase::StepLane(Lanes& lanes, size_t i)
  {
    Active& e = *lanes.edge(i);
    if (i > 0) lanes.edge(i - 1)->curr_x = lanes.x(i - 1);
    if (i + 1 < lanes.count) lanes.edge(i + 1)->curr_x = lanes.x(i + 1);
    const size_t changes = join_changes_;
    if (IsHotEdge(e)) AddOutPt(e, e.top);
    UpdateEdgeIntoAEL(&e);
    int64_t values[Lanes::Fields];
    lanes.rough.Assign(i, Lanes::Read(values, e, lanes.level));
    for (int field = 0; field < Lanes::Fields; ++field) lanes.fields[field][i] = values[field];
    if (join_changes_ != changes) MarkLanes(lanes, i > 0 ? i - 1 : 0, i + 2);
  }

  bool ClipperBase::EndLanes(Lanes& lanes)
  {
    for (size_t i = lanes.ending.First(lanes.count); i != LaneBits::none; i = lanes.ending.First(lanes.count, i))
    {
      Active& e = *lanes.edge(i);
      if (!IsMaxima(e))
      {
        if (lanes.fields[Lanes::NextY][i] == e.top.y) return false;
        StepLane(lanes, i);
        lanes.ending.Assign(i, false);
        continue;
      }
      if (i + 1 >= lanes.count || IsOpenEnd(e) || lanes.edge(i + 1)->vertex_top != e.vertex_top) return false;
      const size_t changes = join_changes_;
      DoMaxima(e);
      lanes.ending.Close(i, lanes.count);
      lanes.Close(i);
      if (join_changes_ != changes) MarkLanes(lanes, i > 0 ? i - 1 : 0, i + 1);
    }
    return true;
  }

  void ClipperBase::EndBeam(Lanes& lanes)
  {
    beam_sorted_ = true;
    if (ending_edges_.size() <= lanes.count) ending_edges_.resize(2 * lanes.count + 16);
    ending_count_ = 0;
    for (size_t i = lanes.ending.First(lanes.count); i != LaneBits::none; i = lanes.ending.First(lanes.count, i))
    {
      ending_edges_[ending_count_++] = lanes.edge(i);
      lanes.ending.Assign(i, false);
    }
    DoTopOfScanbeam(lanes.level);
  }

  Active* ClipperBase::NewBound(LocalMinima& minima, bool ascending)
  {
    Active* const bound = NewActive();
    ++side_active_[static_cast<int>(minima.polytype)];
    bound->bot = minima.vertex->pt;
    bound->curr_x = bound->bot.x;
    bound->wind_dx = ascending ? 1 : -1;
    bound->vertex_top = ascending ? minima.vertex->next : minima.vertex->prev;
    bound->top = bound->vertex_top->pt;
    bound->local_min = &minima;
    bound->polytype = minima.polytype;
    bound->is_open = false;
    SetDx(*bound);
    return bound;
  }

  bool ClipperBase::InsertMinimaIntoLanes(Lanes& lanes, const int64_t y)
  {
    LocalMinima* minima;
    while (current_locmin_iter_ != minima_list_.end() && (*current_locmin_iter_)->vertex->pt.y == y)
    {
      if ((*current_locmin_iter_)->is_open || lanes.count + 2 > Lanes::limit) return false;
      PopLocalMinima(y, minima);
      Active* left = NewBound(*minima, false);
      Active* right = NewBound(*minima, true);
      if (IsHorizontal(*left))
      {
        if (IsHeadingRightHorz(*left)) SwapActives(left, right);
      }
      else if (IsHorizontal(*right))
      {
        if (IsHeadingLeftHorz(*right)) SwapActives(left, right);
      }
      else if (left->dx < right->dx)
        SwapActives(left, right);
      left->is_left_bound = true;
      right->is_left_bound = false;

      size_t at = lanes.LeftOf(left->curr_x);
      for (; at < lanes.count; ++at)
      {
        lanes.edge(at)->curr_x = lanes.x(at);
        if (!IsValidAelOrder(*lanes.edge(at), *left)) break;
      }
      if (at > 0 && at < lanes.count && lanes.edge(at - 1)->join_with == JoinWith::Right)
        lanes.edge(++at - 1)->curr_x = lanes.x(at - 1);
      Active* const before = at > 0 ? lanes.edge(at - 1) : nullptr;
      Active* const beyond = at < lanes.count ? lanes.edge(at) : nullptr;
      left->prev_in_ael = before;
      left->next_in_ael = beyond;
      if (beyond) beyond->prev_in_ael = left;
      if (before)
      {
        before->next_in_ael = left;
        before->curr_x = lanes.x(at - 1);
      }
      else
        actives_ = left;
      SetWindCountForClosedPathEdge(*left);
      right->wind_cnt = left->wind_cnt;
      right->wind_cnt2 = left->wind_cnt2;
      InsertRightEdge(*left, *right);
      active_count_ += 2;
      const size_t changes = join_changes_;
      if (IsContributingClosed(*left))
      {
        AddLocalMinPoly(*left, *right, left->bot, true);
        if (!IsHorizontal(*left)) CheckJoinLeft(*left, left->bot);
      }
      size_t passed = 0;
      for (; at + passed < lanes.count; ++passed)
      {
        Active& next = *lanes.edge(at + passed);
        next.curr_x = lanes.x(at + passed);
        if (!IsValidAelOrder(next, *right)) break;
        IntersectEdges(*right, next, right->bot);
        SwapPositionsInAEL(*right, next);
      }
      if (IsHorizontal(*right)) PushHorz(*right);
      else if (IsHotEdge(*right)) CheckJoinRight(*right, right->bot);
      if (IsHorizontal(*left)) PushHorz(*left);

      lanes.Open(at, *left, *right, y);
      for (size_t i = 0; i < passed; ++i) lanes.Swap(at + 1 + i);
      if (join_changes_ != changes) MarkLanes(lanes, at > 0 ? at - 1 : 0, at + passed + 4);
      else
        for (size_t i = at; i < at + passed + 2; ++i) lanes.hot.Assign(i, IsHotEdge(*lanes.edge(i)));
    }
    return true;
  }

  void ClipperBase::SweepLanes(int64_t y)
  {
    Lanes lanes;
    bool loaded = false;
    const auto unload = [&lanes, &loaded]() {
      if (loaded)
        for (size_t i = 0; i < lanes.count; ++i) lanes.edge(i)->curr_x = lanes.x(i);
      loaded = false;
    };
    in_lanes_ = true;
    while (succeeded_)
    {
      if (current_locmin_iter_ != minima_list_.end() && (*current_locmin_iter_)->vertex->pt.y == y)
        if (!loaded || !InsertMinimaIntoLanes(lanes, y))
        {
          unload();
          InsertLocalMinimaIntoAEL(y);
        }
      Active* e;
      if (sel_)
      {
        unload();
        while (PopHorz(e)) DoHorizontal(*e);
      }
      if (horz_seg_list_.size() > 0)
      {
        ConvertHorzSegsToJoins();
        horz_seg_list_.clear();
      }
      const bool more = current_locmin_iter_ != minima_list_.end();
      const int64_t stop = more ? (*current_locmin_iter_)->vertex->pt.y : no_beam;
      if (!actives_)
      {
        if (!more) break;
        y = stop;
        loaded = false;
        continue;
      }
      bot_y_ = y;
      if (active_count_ > Lanes::limit)
      {
        unload();
        int64_t next = stop;
        for (e = actives_; e; e = e->next_in_ael)
          if (e->top.y < y) next = std::max(next, e->top.y);
        if (next == no_beam) break;
        y = next;
        DoIntersections(y);
        DoTopOfScanbeam(y);
        while (PopHorz(e)) DoHorizontal(*e);
        continue;
      }

      Halt halt;
      for (; ; )
      {
        if (!loaded) LoadLanes(lanes, y);
        loaded = true;
        halt = RunBeams(lanes, y, stop);
        if (halt == Halt::Full) outpt_nodes_.Grow();
        else if (halt != Halt::Crossed) break;
        else if (!CrossLanes(lanes)) SortLanes(lanes);
      }
      if (halt == Halt::Empty) break;
      if (halt == Halt::AtStop) continue;
      y = lanes.level;
      if (halt == Halt::Joining)
      {
        const size_t i = lanes.lane;
        e = lanes.edge(i);
        e->curr_x = lanes.x(i);
        if (i > 0) lanes.edge(i - 1)->curr_x = lanes.x(i - 1);
        if (i + 1 < lanes.count) lanes.edge(i + 1)->curr_x = lanes.x(i + 1);
        const size_t changes = join_changes_;
        CheckJoinLeft(*e, e->bot);
        CheckJoinRight(*e, e->bot, true);
        if (join_changes_ != changes) MarkLanes(lanes, i > 0 ? i - 1 : 0, i + 2);
        for (size_t rest = lanes.ending.First(lanes.count); rest != LaneBits::none; rest = lanes.ending.First(lanes.count, rest))
        {
          lanes.ending.Assign(rest, false);
          StepLane(lanes, rest);
        }
        continue;
      }
      if (EndLanes(lanes)) continue;
      unload();
      EndBeam(lanes);
      while (PopHorz(e)) DoHorizontal(*e);
    }
    in_lanes_ = false;
  }

#undef EACH
#endif

  bool ClipperBase::PopNearScanline(int64_t& y)
  {
    bool found = !scanline_list_.empty();
    if (found) y = scanline_list_.back();
    if (scanline_locmin_iter_ != minima_list_.cend())
    {
      const int64_t minima_y = (*scanline_locmin_iter_)->vertex->pt.y;
      y = found ? std::max(y, minima_y) : minima_y;
      found = true;
    }
    for (const LevelRange& range : levels_)
      if (range.next != range.end)
      {
        y = found ? std::max(y, *range.next) : *range.next;
        found = true;
      }
    if (!found) return false;
    while (!scanline_list_.empty() && scanline_list_.back() == y) scanline_list_.pop_back();
    while (scanline_locmin_iter_ != minima_list_.cend() && (*scanline_locmin_iter_)->vertex->pt.y == y)
      ++scanline_locmin_iter_;
    for (LevelRange& range : levels_)
      while (range.next != range.end && *range.next == y) ++range.next;
    return true;
  }

  bool ClipperBase::StartNear(const PathIndex64* const (&sides)[2], const Rect64& zone, int64_t start)
  {
    std::vector<const PathIndex64::Bound*> waiting[2];
    std::vector<Active*> crossing;
    for (int side = 0; side < 2; ++side)
      for (const PathIndex64::Bound& bound : sides[side]->bounds_)
      {
        if (bound.y < zone.top) break;
        if (!Meets(sides[side]->boxes_[bound.path], zone)) continue;
        if (bound.y <= start)
        {
          waiting[side].push_back(&bound);
          continue;
        }
        for (int dir = 0; dir < 2; ++dir)
        {
          Vertex* top = sides[side]->FindTop(bound, dir, start);
          if (!top) continue;
          Active* edge = NewActive();
          ++active_count_;
          ++side_active_[side];
          edge->polytype = static_cast<PathType>(side);
          edge->is_open = bound.minima->is_open;
          edge->bot = (dir ? top->prev : top->next)->pt;
          edge->top = top->pt;
          edge->vertex_top = top;
          edge->wind_dx = dir ? 1 : -1;
          edge->local_min = bound.minima;
          SetDx(*edge);
          edge->curr_x = TopX(*edge, start);
          crossing.push_back(edge);
        }
      }

    side_minima_[0] = waiting[0].size();
    side_minima_[1] = waiting[1].size();
    minima_list_.reserve(waiting[0].size() + waiting[1].size());
    auto subject = waiting[0].cbegin();
    for (const PathIndex64::Bound* bound : waiting[1])
    {
      while (subject != waiting[0].cend() && ((*subject)->y > bound->y || ((*subject)->y == bound->y && (*subject)->x <= bound->x)))
        minima_list_.push_back((*subject++)->minima);
      minima_list_.push_back(bound->minima);
    }
    while (subject != waiting[0].cend()) minima_list_.push_back((*subject++)->minima);
    minima_list_sorted_ = true;
    current_locmin_iter_ = minima_list_.begin();
    scanline_locmin_iter_ = minima_list_.cbegin();

    std::sort(crossing.begin(), crossing.end(), [](const Active* a, const Active* b) { return a->curr_x < b->curr_x; });
    for (size_t i = 1; i < crossing.size(); ++i)
      if (crossing[i]->curr_x == crossing[i - 1]->curr_x &&
        (crossing[i]->vertex_top != crossing[i - 1]->vertex_top || !IsMaxima(*crossing[i]) || crossing[i]->top.y != start ||
          (i > 1 && crossing[i - 2]->curr_x == crossing[i]->curr_x)))
        return false;
    Active* prev = nullptr;
    ending_count_ = 0;
    for (Active* edge : crossing)
    {
      edge->prev_in_ael = prev;
      if (prev) prev->next_in_ael = edge;
      else actives_ = edge;
      SetWindCountForClosedPathEdge(*edge);
      if (edge->top.y != start) InsertScanline(edge->top.y);
      else ++ending_count_;
      prev = edge;
    }
    return true;
  }

  bool ClipperBase::NearFinished(ClipType ct) const
  {
    const bool finished = (!side_active_[0] && !side_minima_[0]) ||
      (ct == ClipType::Intersection && !side_active_[1] && !side_minima_[1]);
    if (!finished) return false;
    for (const Active* e = actives_; e; e = e->next_in_ael)
      if (e->outrec || (!IsOpen(*e) && e->wind_cnt2 != 0)) return false;
    return true;
  }

  bool ClipperBase::ExecuteNearInternal(ClipType ct, FillRule fillrule, bool use_polytrees, PathIndex64& subject, PathIndex64& clip)
  {
    ClearReuse();
    cliptype_ = ct;
    fillrule_ = fillrule;
    using_polytree_ = use_polytrees;
    has_open_paths_ = subject.is_open_;
    succeeded_ = true;
    sel_ = nullptr;
    if (!subject.vertex_count_ || (ct == ClipType::Intersection && !clip.vertex_count_)) return true;

    const Rect64 area = SolutionArea(ct, subject.box_, clip.box_);
    if (area.left > area.right || area.top > area.bottom) return true;
    const Rect64 zone = Widened(area);
    near_left_ = zone.left;
    near_right_ = zone.right;

    int64_t low = zone.bottom;
    if (subject.is_open_)
      for (const Rect64& box : subject.boxes_)
        if (Meets(box, zone)) low = std::max(low, box.bottom);
    const int64_t start = std::min(subject.LevelBelow(low), clip.LevelBelow(low));
    subject.Collect(zone, start);
    clip.Collect(zone, start);

    const PathIndex64* const sides[2] = { &subject, &clip };
    near_exact_ = true;
    for (int side = 0; side < 2; ++side)
    {
      const std::vector<int64_t>& levels = sides[side]->levels_;
      const int64_t* end = levels.data() + levels.size();
      levels_[side] = { std::upper_bound(levels.data(), end, start, std::greater<int64_t>()), end };
      for (const Rect64& box : sides[side]->boxes_)
        if (!Meets(box, zone) && box.top <= low && box.bottom >= zone.top) near_exact_ = false;
    }
    if (!StartNear(sides, zone, start)) return false;

    int64_t y = start;
    Active* e;
    if (start != no_level)
    {
      while (scanline_locmin_iter_ != minima_list_.cend() && (*scanline_locmin_iter_)->vertex->pt.y == y)
        ++scanline_locmin_iter_;
      beam_sorted_ = false;
      DoTopOfScanbeam(y);
      while (PopHorz(e)) DoHorizontal(*e);
    }
    else if (!PopNearScanline(y)) return true;

    while (succeeded_)
    {
      if (current_locmin_iter_ != minima_list_.end() && (*current_locmin_iter_)->vertex->pt.y == y)
        InsertLocalMinimaIntoAEL(y);
      while (PopHorz(e)) DoHorizontal(*e);
      if (horz_seg_list_.size() > 0)
      {
        ConvertHorzSegsToJoins();
        horz_seg_list_.clear();
      }
      if (NearFinished(ct))
      {
        ProcessHorzJoins();
        return true;
      }
      bot_y_ = y;
      if (!PopNearScanline(y)) return false;
      beam_sorted_ = !actives_ || !actives_->next_in_ael || AdjustCurrX(y);
      if (!beam_sorted_ && BuildIntersectList(y))
      {
        if (near_exact_) ProcessIntersectList();
        else if (!ProcessNearIntersectList()) return false;
        FinishIntersectList(y);
      }
      if (!actives_ || !actives_->next_in_ael) beam_sorted_ = false;
      DoTopOfScanbeam(y);
      while (PopHorz(e)) DoHorizontal(*e);
    }
    return false;
  }

  inline void FixOutRecPts(OutRec* outrec)
  {
    OutPt* op = outrec->pts;
    do {
      op->outrec = outrec;
      op = op->next;
    } while (op != outrec->pts);
  }

  inline bool SetHorzSegHeadingForward(HorzSegment& hs, OutPt* opP, OutPt* opN)
  {
    if (opP->pt.x == opN->pt.x) return false;
    if (opP->pt.x < opN->pt.x)
    {
      hs.left_op = opP;
      hs.right_op = opN;
      hs.left_to_right = true;
    }
    else
    {
      hs.left_op = opN;
      hs.right_op = opP;
      hs.left_to_right = false;
    }
    return true;
  }

  inline bool UpdateHorzSegment(HorzSegment& hs)
  {
    OutPt* op = hs.left_op;
    OutRec* outrec = GetRealOutRec(op->outrec);
    bool outrecHasEdges = outrec->front_edge;
    int64_t curr_y = op->pt.y;
    OutPt* opP = op, * opN = op;
    if (outrecHasEdges)
    {
      OutPt* opA = outrec->pts, * opZ = opA->next;
      while (opP != opZ && opP->prev->pt.y == curr_y)
        opP = opP->prev;
      while (opN != opA && opN->next->pt.y == curr_y)
        opN = opN->next;
    }
    else
    {
      while (opP->prev != opN && opP->prev->pt.y == curr_y)
        opP = opP->prev;
      while (opN->next != opP && opN->next->pt.y == curr_y)
        opN = opN->next;
    }
    bool result =
      SetHorzSegHeadingForward(hs, opP, opN) &&
      !hs.left_op->horz;

    if (result)
      hs.left_op->horz = &hs;
    else
      hs.right_op = nullptr; // (for sorting)
    return result;
  }

  void ClipperBase::ConvertHorzSegsToJoins()
  {
    auto j = std::count_if(horz_seg_list_.begin(),
      horz_seg_list_.end(),
      [](HorzSegment& hs) { return UpdateHorzSegment(hs); });
    if (j < 2) return;

    std::stable_sort(horz_seg_list_.begin(), horz_seg_list_.end(), HorzSegSorter());

    HorzSegmentList::iterator hs1 = horz_seg_list_.begin(), hs2;
    HorzSegmentList::iterator hs_end = hs1 +j;
    HorzSegmentList::iterator hs_end1 = hs_end - 1;

    for (; hs1 != hs_end1; ++hs1)
    {
      for (hs2 = hs1 + 1; hs2 != hs_end; ++hs2)
      {
        if ((hs2->left_op->pt.x >= hs1->right_op->pt.x) ||
          (hs2->left_to_right == hs1->left_to_right) ||
          (hs2->right_op->pt.x <= hs1->left_op->pt.x)) continue;
        int64_t curr_y = hs1->left_op->pt.y;
        if (hs1->left_to_right)
        {
          while (hs1->left_op->next->pt.y == curr_y &&
            hs1->left_op->next->pt.x <= hs2->left_op->pt.x)
            hs1->left_op = hs1->left_op->next;
          while (hs2->left_op->prev->pt.y == curr_y &&
            hs2->left_op->prev->pt.x <= hs1->left_op->pt.x)
            hs2->left_op = hs2->left_op->prev;
          HorzJoin join = HorzJoin(
            DuplicateOp(hs1->left_op, true),
            DuplicateOp(hs2->left_op, false));
          horz_join_list_.emplace_back(join);
        }
        else
        {
          while (hs1->left_op->prev->pt.y == curr_y &&
            hs1->left_op->prev->pt.x <= hs2->left_op->pt.x)
            hs1->left_op = hs1->left_op->prev;
          while (hs2->left_op->next->pt.y == curr_y &&
            hs2->left_op->next->pt.x <= hs1->left_op->pt.x)
            hs2->left_op = hs2->left_op->next;
          HorzJoin join = HorzJoin(
            DuplicateOp(hs2->left_op, true),
            DuplicateOp(hs1->left_op, false));
          horz_join_list_.emplace_back(join);
        }
      }
    }
  }

  void MoveSplits(OutRec* fromOr, OutRec* toOr)
  {
    if (!toOr->splits) toOr->splits = new OutRecList();
    OutRecList::iterator orIter = fromOr->splits->begin();
    for (; orIter != fromOr->splits->end(); ++orIter)
      if (toOr != *orIter) // #987
        toOr->splits->emplace_back(*orIter);
    fromOr->splits->clear();
  }

  void ClipperBase::ProcessHorzJoins()
  {
    for (const HorzJoin& j : horz_join_list_)
    {
      OutRec* or1 = GetRealOutRec(j.op1->outrec);
      OutRec* or2 = GetRealOutRec(j.op2->outrec);

      OutPt* op1b = j.op1->next;
      OutPt* op2b = j.op2->prev;
      j.op1->next = j.op2;
      j.op2->prev = j.op1;
      op1b->prev = op2b;
      op2b->next = op1b;

      if (or1 == or2) // 'join' is really a split
      {
        or2 = NewOutRec();
        or2->pts = op1b;
        FixOutRecPts(or2);

        //if or1->pts has moved to or2 then update or1->pts!!
        if (or1->pts->outrec == or2)
        {
          or1->pts = j.op1;
          or1->pts->outrec = or1;
        }

        if (using_polytree_) //#498, #520, #584, D#576, #618
        {          
          if (Path2ContainsPath1(or1->pts, or2->pts))
          {
            //swap or1's & or2's pts
            OutPt* tmp = or1->pts;
            or1->pts = or2->pts;
            or2->pts = tmp;
            FixOutRecPts(or1);
            FixOutRecPts(or2);
            //or2 is now inside or1
            or2->owner = or1;
          }
          else if (Path2ContainsPath1(or2->pts, or1->pts))
          {
            or2->owner = or1;
          }
          else
            or2->owner = or1->owner;

          if (!or1->splits) or1->splits = new OutRecList();
          or1->splits->emplace_back(or2);
        }
        else
          or2->owner = or1;
      }
      else // joining, not splitting
      {
        or2->pts = nullptr;
        if (using_polytree_)
        {
          SetOwner(or2, or1);
          if (or2->splits) 
            MoveSplits(or2, or1); //#618
        }
        else
          or2->owner = or1;
      }
    }
  }

  inline void ClipperBase::DoIntersections(const int64_t top_y)
  {
    beam_sorted_ = false;
    if (!actives_ || !actives_->next_in_ael) return;
    beam_sorted_ = AdjustCurrX(top_y);
    if (!beam_sorted_ && BuildIntersectList(top_y))
    {
      ProcessIntersectList();
      FinishIntersectList(top_y);
    }
  }

  void ClipperBase::AddNewIntersectNode(Active& e1, Active& e2, const int64_t top_y, const int64_t e1_x)
  {
    Point64 ip;
    if (!GetLineIntersectPt(e1.bot, e1.top, e2.bot, e2.top, ip))
      ip = Point64(e1_x, top_y); //parallel edges

    //rounding errors can occasionally place the calculated intersection
    //point either below or above the scanbeam, so check and correct ...
    if (ip.y > bot_y_ || ip.y < top_y)
    {
      double abs_dx1 = std::fabs(e1.dx);
      double abs_dx2 = std::fabs(e2.dx);
      if (abs_dx1 > 100 && abs_dx2 > 100)
      {
        if (abs_dx1 > abs_dx2)
          ip = GetClosestPointOnSegment(ip, e1.bot, e1.top);
        else
          ip = GetClosestPointOnSegment(ip, e2.bot, e2.top);
      }
      else if (abs_dx1 > 100)
        ip = GetClosestPointOnSegment(ip, e1.bot, e1.top);
      else if (abs_dx2 > 100)
        ip = GetClosestPointOnSegment(ip, e2.bot, e2.top);
      else
      {
        if (ip.y < top_y) ip.y = top_y;
        else ip.y = bot_y_;
        if (abs_dx1 < abs_dx2) ip.x = TopX(e1, ip.y);
        else ip.x = TopX(e2, ip.y);
      }
    }
    intersect_nodes_.emplace_back(&e1, &e2, ip);
  }

  bool ClipperBase::BuildIntersectList(const int64_t top_y)
  {
    if (beam_x_.size() < 2 * active_count_)
    {
      beam_x_.resize(4 * active_count_);
      beam_edges_.resize(4 * active_count_);
    }
    int64_t* const xs = beam_x_.data();
    Active** const edges = beam_edges_.data();
    size_t count = 0;
    for (Active* e = actives_; e; e = e->next_in_ael)
    {
      xs[count] = e->curr_x;
      edges[count++] = e;
    }
    return SortBeam(count, top_y);
  }

  bool ClipperBase::SortBeam(const size_t count, const int64_t top_y)
  {
    int64_t* const xs = beam_x_.data();
    Active** const edges = beam_edges_.data();
    int64_t* const left_xs = xs + count;
    Active** const left_edges = edges + count;

    for (size_t width = 1; width < count; width *= 2)
      for (size_t low = 0; low + width < count; low += 2 * width)
      {
        const size_t mid = low + width;
        if (xs[mid - 1] <= xs[mid]) continue;
        const size_t high = std::min(mid + width, count);
        size_t out = mid - 1;
        while (out > low && xs[out - 1] > xs[mid]) --out;
        const size_t left_count = mid - out;
        std::copy(xs + out, xs + mid, left_xs);
        std::copy(edges + out, edges + mid, left_edges);
        size_t left = 0, right = mid;
        while (left < left_count && right < high)
        {
          if (xs[right] < left_xs[left])
          {
            for (size_t i = left_count; i-- > left; )
              AddNewIntersectNode(*left_edges[i], *edges[right], top_y, left_xs[i]);
            xs[out] = xs[right];
            edges[out++] = edges[right++];
          }
          else
          {
            xs[out] = left_xs[left];
            edges[out++] = left_edges[left++];
          }
        }
        std::copy(left_xs + left, left_xs + left_count, xs + out);
        std::copy(left_edges + left, left_edges + left_count, edges + out);
      }
    return intersect_nodes_.size() > 0;
  }

  static inline int BitCount(uint64_t value)
  {
    int bits = 0;
    while (value >> bits) bits = bits < 63 ? bits + 1 : 64;
    return bits;
  }

#if defined(__GLIBCXX__)
  static inline void MoveMedianToFirst(uint64_t* first, uint64_t* a, uint64_t* b, uint64_t* c, int shift)
  {
    const uint64_t x = *a >> shift, y = *b >> shift, z = *c >> shift;
    if (x < y) std::swap(*first, y < z ? *b : x < z ? *c : *a);
    else std::swap(*first, x < z ? *a : y < z ? *c : *b);
  }

  static size_t PartitionKeys(uint64_t* keys, size_t count, uint64_t pivot, int shift, uint64_t* spare)
  {
    const uint64_t mask = (uint64_t(1) << shift) - 1;
    const uint64_t low = pivot & ~mask, high = pivot | mask;
    uint64_t* const lefts = spare, * const rights = spare + count + 1;
    size_t left_count = 0, right_count = 0;
    for (size_t i = 0; i < count; ++i)
    {
      lefts[left_count] = i;
      left_count += keys[i] >= low;
      rights[right_count] = count - 1 - i;
      right_count += keys[count - 1 - i] <= high;
    }
    size_t swaps = 0;
    const size_t limit = std::min(left_count, right_count);
    for (; swaps < limit && lefts[swaps] < rights[swaps]; ++swaps)
      std::swap(keys[lefts[swaps]], keys[rights[swaps]]);
    size_t cut = count;
    if (swaps < left_count) cut = lefts[swaps];
    if (swaps > 0) cut = std::min<size_t>(cut, rights[swaps - 1]);
    return cut;
  }

  static void RankKeys(uint64_t* keys, size_t count, int shift)
  {
    uint64_t values[16], sorted[16];
    uint32_t ranks[16];
    for (size_t i = 0; i < count; ++i)
    {
      values[i] = keys[i] >> shift;
      uint32_t rank = static_cast<uint32_t>(i);
      for (size_t j = 0; j < i; ++j)
      {
        const uint32_t before = values[i] < values[j];
        ranks[j] += before;
        rank -= before;
      }
      ranks[i] = rank;
    }
    for (size_t i = 0; i < count; ++i) sorted[ranks[i]] = keys[i];
    std::copy(sorted, sorted + count, keys);
  }

  static bool SortKeys(uint64_t* keys, size_t count, int shift, int depth, uint64_t* spare)
  {
    while (count > 16)
    {
      if (depth-- == 0) return false;
      MoveMedianToFirst(keys, keys + 1, keys + count / 2, keys + count - 1, shift);
      const size_t cut = 1 + PartitionKeys(keys + 1, count - 1, keys[0], shift, spare);
      if (!SortKeys(keys + cut, count - cut, shift, depth, spare)) return false;
      count = cut;
    }
    RankKeys(keys, count, shift);
    return true;
  }
#endif

  bool ClipperBase::PackNodeKeys(int& index_bits)
  {
    const size_t count = intersect_nodes_.size();
    int64_t left = intersect_nodes_[0].pt.x, right = left;
    int64_t top = intersect_nodes_[0].pt.y, bottom = top;
    for (const IntersectNode& node : intersect_nodes_)
    {
      left = std::min(left, node.pt.x);
      right = std::max(right, node.pt.x);
      top = std::min(top, node.pt.y);
      bottom = std::max(bottom, node.pt.y);
    }
    index_bits = BitCount(count - 1);
    const int x_shift = index_bits;
    const int y_shift = x_shift + BitCount(static_cast<uint64_t>(right) - static_cast<uint64_t>(left));
    if (y_shift + BitCount(static_cast<uint64_t>(bottom) - static_cast<uint64_t>(top)) > 63) return false;
    if (node_keys_.size() < 3 * count) node_keys_.resize(6 * count);
    for (size_t i = 0; i < count; ++i)
    {
      const Point64& pt = intersect_nodes_[i].pt;
      node_keys_[i] = (static_cast<uint64_t>(bottom - pt.y) << y_shift) | (static_cast<uint64_t>(pt.x - left) << x_shift) | i;
    }
    return true;
  }

  void ClipperBase::ProcessManyIntersections()
  {
    const size_t count = intersect_nodes_.size();
    bool sorted = false;
#if defined(__GLIBCXX__)
    int index_bits;
    if (PackNodeKeys(index_bits))
    {
      uint64_t* const packed = node_keys_.data();
      sorted = SortKeys(packed, count, index_bits, 2 * (BitCount(count) - 1), packed + count);
      const uint64_t mask = (uint64_t(1) << index_bits) - 1;
      for (size_t i = 0; i < count; ++i) packed[i] &= mask;
    }
#endif
    if (!sorted)
    {
      std::sort(intersect_nodes_.begin(), intersect_nodes_.end(), IntersectListSorter());
      if (node_keys_.size() < count) node_keys_.resize(count);
      std::iota(node_keys_.begin(), node_keys_.begin() + count, uint64_t(0));
    }
    uint64_t* const keys = node_keys_.data();
    for (size_t i = 0; i < count; ++i)
    {
      if (!EdgesAdjacentInAEL(intersect_nodes_[keys[i]]))
      {
        size_t j = i + 1;
        while (!EdgesAdjacentInAEL(intersect_nodes_[keys[j]])) ++j;
        std::swap(keys[i], keys[j]);
      }
      ApplyIntersectNode(intersect_nodes_[keys[i]]);
    }
  }

  void ClipperBase::ProcessIntersectList()
  {
    if (intersect_nodes_.size() > 16)
    {
      ProcessManyIntersections();
      return;
    }
    if (intersect_nodes_.size() > 1)
      std::sort(intersect_nodes_.begin(), intersect_nodes_.end(), IntersectListSorter());

    IntersectNodeList::iterator node_iter, node_iter2;
    for (node_iter = intersect_nodes_.begin();
      node_iter != intersect_nodes_.end();  ++node_iter)
    {
      if (!EdgesAdjacentInAEL(*node_iter))
      {
        node_iter2 = node_iter + 1;
        while (!EdgesAdjacentInAEL(*node_iter2)) ++node_iter2;
        std::swap(*node_iter, *node_iter2);
      }

      ApplyIntersectNode(*node_iter);
    }
  }

  inline void ClipperBase::ApplyIntersectNode(IntersectNode& node)
  {
    IntersectEdges(*node.edge1, *node.edge2, node.pt);
    SwapPositionsInAEL(*node.edge1, *node.edge2);

    node.edge1->curr_x = node.pt.x;
    node.edge2->curr_x = node.pt.x;
    CheckJoinLeft(*node.edge2, node.pt, true);
    CheckJoinRight(*node.edge1, node.pt, true);
  }

  void ClipperBase::FinishIntersectList(const int64_t top_y)
  {
    for (const IntersectNode& node : intersect_nodes_)
    {
      node.edge1->curr_x = TopX(*node.edge1, top_y);
      node.edge2->curr_x = TopX(*node.edge2, top_y);
    }
    intersect_nodes_.clear();
  }

  bool ClipperBase::NodesKeepOrder() const
  {
    enum { Left = 1, Right = 2, Inside = 4, Across = 8 };
    const auto place = [this](const Active& e) {
      const int64_t x = TopX(e, bot_y_);
      const int64_t low = std::min(x, e.curr_x), high = std::max(x, e.curr_x);
      if (high < near_left_) return int(Left);
      if (low > near_right_) return int(Right);
      return int(low >= near_left_ && high <= near_right_ ? Inside : Across);
    };
    const IntersectNode* prev = nullptr;
    bool across = false;
    for (const IntersectNode& node : intersect_nodes_)
    {
      const int places = place(*node.edge1) | place(*node.edge2);
      if (places == Left || places == Right) continue;
      across = across || places != Inside;
      if (prev && (across || prev->pt == node.pt)) return false;
      prev = &node;
    }
    return true;
  }

  bool ClipperBase::ProcessNearIntersectList()
  {
    std::sort(intersect_nodes_.begin(), intersect_nodes_.end(), IntersectListSorter());
    if (!NodesKeepOrder()) return false;
    for (IntersectNode& node : intersect_nodes_)
    {
      if (!EdgesAdjacentInAEL(node)) return false;
      ApplyIntersectNode(node);
    }
    return true;
  }

  void ClipperBase::SwapPositionsInAEL(Active& e1, Active& e2)
  {
    //preconditon: e1 must be immediately to the left of e2
    Active* next = e2.next_in_ael;
    if (next) next->prev_in_ael = &e1;
    Active* prev = e1.prev_in_ael;
    if (prev) prev->next_in_ael = &e2;
    e2.prev_in_ael = prev;
    e2.next_in_ael = &e1;
    e1.prev_in_ael = &e2;
    e1.next_in_ael = next;
    if (!e2.prev_in_ael) actives_ = &e2;
  }

  inline OutPt* GetLastOp(const Active& hot_edge)
  {
    OutRec* outrec = hot_edge.outrec;
    OutPt* result = outrec->pts;
    if (&hot_edge != outrec->front_edge)
      result = result->next;
    return result;
  }

  void ClipperBase::AddTrialHorzJoin(OutPt* op)
  {
    if (op->outrec->is_open) return;
    horz_seg_list_.emplace_back(op);
  }

  bool ClipperBase::ResetHorzDirection(const Active& horz,
    const Vertex* max_vertex, int64_t& horz_left, int64_t& horz_right)
  {
    if (horz.bot.x == horz.top.x)
    {
      //the horizontal edge is going nowhere ...
      horz_left = horz.curr_x;
      horz_right = horz.curr_x;
      Active* e = horz.next_in_ael;
      while (e && e->vertex_top != max_vertex) e = e->next_in_ael;
      return e != nullptr;
    }
    else if (horz.curr_x < horz.top.x)
    {
      horz_left = horz.curr_x;
      horz_right = horz.top.x;
      return true;
    }
    else
    {
      horz_left = horz.top.x;
      horz_right = horz.curr_x;
      return false;  // right to left
    }
  }

  void ClipperBase::DoHorizontal(Active& horz)
    /*******************************************************************************
        * Notes: Horizontal edges (HEs) at scanline intersections (ie at the top or    *
        * bottom of a scanbeam) are processed as if layered.The order in which HEs     *
        * are processed doesn't matter. HEs intersect with the bottom vertices of      *
        * other HEs[#] and with non-horizontal edges [*]. Once these intersections     *
        * are completed, intermediate HEs are 'promoted' to the next edge in their     *
        * bounds, and they in turn may be intersected[%] by other HEs.                 *
        *                                                                              *
        * eg: 3 horizontals at a scanline:    /   |                     /           /  *
        *              |                     /    |     (HE3)o ========%========== o   *
        *              o ======= o(HE2)     /     |         /         /                *
        *          o ============#=========*======*========#=========o (HE1)           *
        *         /              |        /       |       /                            *
        *******************************************************************************/
  {
    Point64 pt;
    bool horzIsOpen = IsOpen(horz);
    int64_t y = horz.bot.y;
    Vertex* vertex_max;
    if (horzIsOpen)
      vertex_max = GetCurrYMaximaVertex_Open(horz);
    else
      vertex_max = GetCurrYMaximaVertex(horz);

    //// remove 180 deg.spikes and also simplify
    //// consecutive horizontals when PreserveCollinear = true
    //if (!horzIsOpen && vertex_max != horz.vertex_top)
    //  TrimHorz(horz, PreserveCollinear);

    int64_t horz_left, horz_right;
    bool is_left_to_right =
      ResetHorzDirection(horz, vertex_max, horz_left, horz_right);

    if (IsHotEdge(horz))
    {
#ifdef USINGZ
      OutPt* op = AddOutPt(horz, Point64(horz.curr_x, y, horz.bot.z));
#else
      OutPt* op = AddOutPt(horz, Point64(horz.curr_x, y));
#endif
      AddTrialHorzJoin(op);
    }

    while (true) // loop through consec. horizontal edges
    {
      Active* e;
      if (is_left_to_right) e = horz.next_in_ael;
      else e = horz.prev_in_ael;

      while (e)
      {
        if (e->vertex_top == vertex_max)
        {
          if (IsHotEdge(horz) && IsJoined(*e))
            Split(*e, e->top);

          //if (IsHotEdge(horz) != IsHotEdge(*e))
          //    DoError(undefined_error_i);

          if (IsHotEdge(horz))
          {
            while (horz.vertex_top != vertex_max)
            {
              AddOutPt(horz, horz.top);
              UpdateEdgeIntoAEL(&horz);
            }
            if (is_left_to_right)
              AddLocalMaxPoly(horz, *e, horz.top);
            else
              AddLocalMaxPoly(*e, horz, horz.top);
          }
          DeleteFromAEL(*e);
          DeleteFromAEL(horz);
          return;
        }

        //if horzEdge is a maxima, keep going until we reach
        //its maxima pair, otherwise check for break conditions
        if (vertex_max != horz.vertex_top || IsOpenEnd(horz))
        {
          //otherwise stop when 'ae' is beyond the end of the horizontal line
          if ((is_left_to_right && e->curr_x > horz_right) ||
            (!is_left_to_right && e->curr_x < horz_left)) break;

          if (e->curr_x == horz.top.x && !IsHorizontal(*e))
          {
            pt = NextVertex(horz)->pt;
            if (is_left_to_right)
            {
              //with open paths we'll only break once past horz's end
              if (IsOpen(*e) && !IsSamePolyType(*e, horz) && !IsHotEdge(*e))
              {
                if (TopX(*e, pt.y) > pt.x) break;
              }
              //otherwise we'll only break when horz's outslope is greater than e's
              else if (TopX(*e, pt.y) >= pt.x) break;
            }
            else
            {
              if (IsOpen(*e) && !IsSamePolyType(*e, horz) && !IsHotEdge(*e))
              {
                if (TopX(*e, pt.y) < pt.x) break;
              }
              else if (TopX(*e, pt.y) <= pt.x) break;
            }
          }
        }

        pt = Point64(e->curr_x, horz.bot.y);
        if (is_left_to_right)
        {
          IntersectEdges(horz, *e, pt);
          SwapPositionsInAEL(horz, *e);
          CheckJoinLeft(*e, pt);
          horz.curr_x = e->curr_x;
          e = horz.next_in_ael;
        }
        else
        {
          IntersectEdges(*e, horz, pt);
          SwapPositionsInAEL(*e, horz);
          CheckJoinRight(*e, pt);
          horz.curr_x = e->curr_x;
          e = horz.prev_in_ael;
        }

        if (horz.outrec)
        {
          //nb: The outrec containing the op returned by IntersectEdges
          //above may no longer be associated with horzEdge.
          AddTrialHorzJoin(GetLastOp(horz));
        }
      }

      //check if we've finished with (consecutive) horizontals ...
      if (horzIsOpen && IsOpenEnd(horz)) // ie open at top
      {
        if (IsHotEdge(horz))
        {
          AddOutPt(horz, horz.top);
          if (IsFront(horz))
            horz.outrec->front_edge = nullptr;
          else
            horz.outrec->back_edge = nullptr;
          horz.outrec = nullptr;
        }
        DeleteFromAEL(horz);
        return;
      }
      else if (NextVertex(horz)->pt.y != horz.top.y)
        break;

      //still more horizontals in bound to process ...
      if (IsHotEdge(horz))
        AddOutPt(horz, horz.top);
      UpdateEdgeIntoAEL(&horz);

      is_left_to_right =
        ResetHorzDirection(horz, vertex_max, horz_left, horz_right);
    }

    if (IsHotEdge(horz))
    {
      OutPt* op = AddOutPt(horz, horz.top);
      AddTrialHorzJoin(op);
    }

    UpdateEdgeIntoAEL(&horz); // end of an intermediate horiz.
  }

  void ClipperBase::DoTopOfScanbeam(const int64_t y)
  {
    sel_ = nullptr;
    if (!actives_) return;
    if (!actives_->next_in_ael)
    {
      Active* e = actives_;
      if (e->top.y == y)
      {
        e->curr_x = e->top.x;
        if (IsMaxima(*e))
          DoMaxima(*e);
        else
        {
          if (IsHotEdge(*e)) AddOutPt(*e, e->top);
          UpdateEdgeIntoAEL(e);
          if (IsHorizontal(*e)) PushHorz(*e);
        }
      }
      else
        e->curr_x = TopX(*e, y);
      return;
    }
    if (ending_count_ == 0) return;
    if (beam_sorted_)
    {
      for (size_t i = 0; i < ending_count_; ++i)
      {
        Active* edge = ending_edges_[i];
        if (!edge) continue;
        if (IsMaxima(*edge))
        {
          if (!IsOpenEnd(*edge))
            if (Active* pair = GetMaximaPair(*edge))
              for (size_t j = i + 1; j < ending_count_; ++j)
                if (ending_edges_[j] == pair)
                {
                  ending_edges_[j] = nullptr;
                  break;
                }
          DoMaxima(*edge);
          continue;
        }
        if (IsHotEdge(*edge)) AddOutPt(*edge, edge->top);
        UpdateEdgeIntoAEL(edge);
        if (IsHorizontal(*edge)) PushHorz(*edge);
      }
      return;
    }
    Active* e = actives_;
    while (e)
    {
      if (e->top.y == y)
      {
        e->curr_x = e->top.x;
        if (IsMaxima(*e))
        {
          e = DoMaxima(*e);
          continue;
        }
        else
        {
          if (IsHotEdge(*e)) AddOutPt(*e, e->top);
          UpdateEdgeIntoAEL(e);
          if (IsHorizontal(*e))
            PushHorz(*e);
        }
      }

      e = e->next_in_ael;
    }
  }


  Active* ClipperBase::DoMaxima(Active& e)
  {
    Active* next_e, * prev_e, * max_pair;
    prev_e = e.prev_in_ael;
    next_e = e.next_in_ael;
    if (IsOpenEnd(e))
    {
      if (IsHotEdge(e)) AddOutPt(e, e.top);
      if (!IsHorizontal(e))
      {
        if (IsHotEdge(e))
        {
          if (IsFront(e))
            e.outrec->front_edge = nullptr;
          else
            e.outrec->back_edge = nullptr;
          e.outrec = nullptr;
        }
        DeleteFromAEL(e);
      }
      return next_e;
    }

    max_pair = GetMaximaPair(e);
    if (!max_pair) return next_e;  // eMaxPair is horizontal

    if (IsJoined(e)) Split(e, e.top);
    if (IsJoined(*max_pair)) Split(*max_pair, max_pair->top);

    //only non-horizontal maxima here.
    //process any edges between maxima pair ...
    while (next_e != max_pair)
    {
      IntersectEdges(e, *next_e, e.top);
      SwapPositionsInAEL(e, *next_e);
      next_e = e.next_in_ael;
    }

    if (IsOpen(e))
    {
      if (IsHotEdge(e))
        AddLocalMaxPoly(e, *max_pair, e.top);
      DeleteFromAEL(*max_pair);
      DeleteFromAEL(e);
      return (prev_e ? prev_e->next_in_ael : actives_);
    }

    // e.next_in_ael== max_pair ...
    if (IsHotEdge(e))
      AddLocalMaxPoly(e, *max_pair, e.top);

    DeleteFromAEL(e);
    DeleteFromAEL(*max_pair);
    return (prev_e ? prev_e->next_in_ael : actives_);
  }

  void ClipperBase::Split(Active& e, const Point64& pt)
  {
    ++join_changes_;
    if (e.join_with == JoinWith::Right)
    {
      e.join_with = JoinWith::NoJoin;
      e.next_in_ael->join_with = JoinWith::NoJoin;
      AddLocalMinPoly(e, *e.next_in_ael, pt, true);
    }
    else
    {
      e.join_with = JoinWith::NoJoin;
      e.prev_in_ael->join_with = JoinWith::NoJoin;
      AddLocalMinPoly(*e.prev_in_ael, e, pt, true);
    }
  }

  void ClipperBase::JoinLeft(Active& e,
    const Point64& pt, bool check_curr_x)
  {
    Active* prev = e.prev_in_ael;
    if (IsHorizontal(e) || IsHorizontal(*prev) ||
      IsOpen(e) || IsOpen(*prev)) return;
    if ((pt.y < e.top.y + 2 || pt.y < prev->top.y + 2) &&
      ((e.bot.y > pt.y) || (prev->bot.y > pt.y))) return;
    if (!IsCollinear(e.top, pt, prev->top)) return;
    if (check_curr_x && PerpendicDistFromLineSqrd(pt, prev->bot, prev->top) > 0.25) return;

    if (e.outrec->idx == prev->outrec->idx)
      AddLocalMaxPoly(*prev, e, pt);
    else if (e.outrec->idx < prev->outrec->idx)
      JoinOutrecPaths(e, *prev);
    else
      JoinOutrecPaths(*prev, e);
    prev->join_with = JoinWith::Right;
    e.join_with = JoinWith::Left;
    ++join_changes_;
  }

  void ClipperBase::JoinRight(Active& e,
    const Point64& pt, bool check_curr_x)
  {
    Active* next = e.next_in_ael;
    if (IsHorizontal(e) || IsHorizontal(*next) ||
      IsOpen(e) || IsOpen(*next)) return;
    if ((pt.y < e.top.y + 2 || pt.y < next->top.y + 2) &&
      ((e.bot.y > pt.y) || (next->bot.y > pt.y))) return;
    if (!IsCollinear(e.top, pt, next->top)) return;
    if (check_curr_x && PerpendicDistFromLineSqrd(pt, next->bot, next->top) > 0.35) return;

    if (e.outrec->idx == next->outrec->idx)
      AddLocalMaxPoly(e, *next, pt);
    else if (e.outrec->idx < next->outrec->idx)
      JoinOutrecPaths(e, *next);
    else
      JoinOutrecPaths(*next, e);

    e.join_with = JoinWith::Right;
    next->join_with = JoinWith::Left;
    ++join_changes_;
  }

  inline bool GetHorzExtendedHorzSeg(OutPt*& op, OutPt*& op2)
  {
    OutRec* outrec = GetRealOutRec(op->outrec);
    op2 = op;
    if (outrec->front_edge)
    {
      while (op->prev != outrec->pts &&
        op->prev->pt.y == op->pt.y) op = op->prev;
      while (op2 != outrec->pts &&
        op2->next->pt.y == op2->pt.y) op2 = op2->next;
      return op2 != op;
    }
    else
    {
      while (op->prev != op2 && op->prev->pt.y == op->pt.y)
        op = op->prev;
      while (op2->next != op && op2->next->pt.y == op2->pt.y)
        op2 = op2->next;
      return op2 != op && op2->next != op;
    }
  }

  bool BuildPath64(OutPt* op, bool reverse, bool isOpen, Path64& path)
  {
    if (!op || op->next == op || (!isOpen && op->next == op->prev))
      return false;

    path.resize(0);
    path.reserve(PointCount(op));
    Point64 lastPt;
    OutPt* op2;
    if (reverse)
    {
      lastPt = op->pt;
      op2 = op->prev;
    }
    else
    {
      op = op->next;
      lastPt = op->pt;
      op2 = op->next;
    }
    path.emplace_back(lastPt);

    while (op2 != op)
    {
      if (op2->pt != lastPt)
      {
        lastPt = op2->pt;
        path.emplace_back(lastPt);
      }
      if (reverse)
        op2 = op2->prev;
      else
        op2 = op2->next;
    }

    if (!isOpen && path.size() == 3 && IsVerySmallTriangle(*op2)) return false;
    else return true;
  }

  bool ClipperBase::CheckBounds(OutRec* outrec)
  {
    if (!outrec->pts) return false;
    if (!outrec->bounds.IsEmpty()) return true;
    if (const size_t count = FlattenPlain(*outrec))
      outrec->path.assign(flat_points_.data(), flat_points_.data() + count);
    else
    {
      CleanCollinear(outrec);
      if (!outrec->pts || !BuildPath64(outrec->pts, reverse_solution_, false, outrec->path)) return false;
    }
    outrec->bounds = BoundsOf(&outrec->path.front().x, outrec->path.size());
    outrec->flat = outrec->path.data();
    outrec->flat_size = outrec->path.size();
    return true;
  }

  bool ClipperBase::CheckSplitOwner(OutRec* outrec, OutRecList* splits)
  {
    // nb: use indexing (not an iterator) in case 'splits' is modified inside this loop (#1029)
    for (size_t idx = 0; idx < splits->size(); ++idx)
    {
      OutRec* split = (*splits)[idx]; 
      if (!split->pts && split->splits && split->recursive_split != outrec) //#942
      {
        split->recursive_split = outrec; // a cycle of pointless splits recursed until the stack overflowed
        if (CheckSplitOwner(outrec, split->splits)) return true;
      }
      split = GetRealOutRec(split);
      if (!split || split == outrec || split->recursive_split == outrec) continue;
      split->recursive_split = outrec; // prevent infinite loops

      if (split->splits && CheckSplitOwner(outrec, split->splits))
        return true;    

      if (!CheckBounds(split) || !split->bounds.Contains(outrec->bounds) ||
        !Path2ContainsPath1(outrec->pts, *split)) continue;
     
      if (!IsValidOwner(outrec, split)) // split is owned by outrec! (#957)
          split->owner = outrec->owner;

      outrec->owner = split;
      return true;
      
    }
    return false;
  }

  void ClipperBase::RecursiveCheckOwners(OutRec* outrec, PolyPath* polypath)
  {
    // pre-condition: outrec will have valid bounds
    // post-condition: if a valid path, outrec will have a polypath

    if (outrec->polypath || outrec->bounds.IsEmpty()) return;
    while (outrec->owner)
    {
      if (outrec->owner->splits && CheckSplitOwner(outrec, outrec->owner->splits)) break;
      if (outrec->owner->pts && CheckBounds(outrec->owner) &&
        outrec->owner->bounds.Contains(outrec->bounds) &&
        Path2ContainsPath1(outrec->pts, *outrec->owner)) break;
      outrec->owner = outrec->owner->owner;
    }

    if (outrec->owner)
    {
      if (!outrec->owner->polypath)
        RecursiveCheckOwners(outrec->owner, polypath);
      outrec->polypath = outrec->owner->polypath->AddChild(std::move(outrec->path));
    }
    else
      outrec->polypath = polypath->AddChild(std::move(outrec->path));
  }

  static bool BuildPath64Direct(OutPt* op, bool reverse, bool isOpen,
    void* ctx, Clipper64::AllocPath64Fn alloc_fn, Clipper64::FinishPath64Fn finish_fn)
  {
    if (!op || op->next == op || (!isOpen && op->next == op->prev))
      return false;

    const size_t n = static_cast<size_t>(PointCount(op));
    int64_t* dst = alloc_fn(ctx, n, isOpen);
    Point64 lastPt;
    OutPt* op2;
    if (reverse)
    {
      lastPt = op->pt;
      op2 = op->prev;
    }
    else
    {
      op = op->next;
      lastPt = op->pt;
      op2 = op->next;
    }
    dst[0] = lastPt.x;
    dst[1] = lastPt.y;
    size_t actual = 1;

    if (reverse)
    {
      while (op2 != op)
      {
        if (op2->pt != lastPt)
        {
          lastPt = op2->pt;
          dst[actual * 2] = lastPt.x;
          dst[actual * 2 + 1] = lastPt.y;
          ++actual;
        }
        op2 = op2->prev;
      }
    }
    else
    {
      while (op2 != op)
      {
        if (op2->pt != lastPt)
        {
          lastPt = op2->pt;
          dst[actual * 2] = lastPt.x;
          dst[actual * 2 + 1] = lastPt.y;
          ++actual;
        }
        op2 = op2->next;
      }
    }

    if (!isOpen && actual == 3 && IsVerySmallTriangle(*op2))
    {
      finish_fn(ctx, 0, isOpen);
      return false;
    }
    finish_fn(ctx, actual, isOpen);
    return true;
  }

  void Clipper64::BuildPaths64Direct(void* ctx, AllocPath64Fn alloc_fn, FinishPath64Fn finish_fn, bool include_open)
  {
#ifndef USINGZ
    if (sweep_done_)
    {
      FlatSweepResult(sweep_, ctx, alloc_fn, finish_fn, include_open);
      return;
    }
#endif
    for (size_t i = 0; i < outrec_list_.size(); ++i)
    {
      OutRec* outrec = outrec_list_[i];
      if (outrec->pts == nullptr) continue;

      if (include_open && outrec->is_open)
      {
        BuildPath64Direct(outrec->pts, reverse_solution_, true, ctx, alloc_fn, finish_fn);
      }
      else if (!outrec->is_open)
      {
        if (const size_t count = FlattenPlain(*outrec))
        {
          std::memcpy(alloc_fn(ctx, count, false), flat_points_.data(), count * sizeof(Point64));
          finish_fn(ctx, count, false);
          continue;
        }
        CleanCollinear(outrec);
        BuildPath64Direct(outrec->pts, reverse_solution_, false, ctx, alloc_fn, finish_fn);
      }
    }
  }

  void Clipper64::BuildPaths64(Paths64& solutionClosed, Paths64* solutionOpen)
  {
#ifndef USINGZ
    if (sweep_done_ && has_open_paths_ && !solutionOpen && !ExecuteOnLists()) return;
    if (sweep_done_)
    {
      FlatSweepResult(sweep_, solutionClosed, solutionOpen);
      return;
    }
#endif
    solutionClosed.resize(0);
    solutionClosed.reserve(outrec_list_.size());
    if (solutionOpen)
    {
      solutionOpen->resize(0);
      solutionOpen->reserve(outrec_list_.size());
    }

    // nb: outrec_list_.size() may change in the following
    // while loop because polygons may be split during
    // calls to CleanCollinear which calls FixSelfIntersects
    for (size_t i = 0; i < outrec_list_.size(); ++i)
    {
      OutRec* outrec = outrec_list_[i];
      if (outrec->pts == nullptr) continue;

      Path64 path;
      if (solutionOpen && outrec->is_open)
      {
        if (BuildPath64(outrec->pts, reverse_solution_, true, path))
          solutionOpen->emplace_back(std::move(path));
      }
      else
      {
        if (const size_t count = FlattenPlain(*outrec))
        {
          solutionClosed.emplace_back(flat_points_.data(), flat_points_.data() + count);
          continue;
        }
        // nb: CleanCollinear can add to outrec_list_
        CleanCollinear(outrec);
        //closed paths should always return a Positive orientation
        if (BuildPath64(outrec->pts, reverse_solution_, false, path))
          solutionClosed.emplace_back(std::move(path));
      }
    }
  }

  void Clipper64::BuildTree64(PolyPath64& polytree, Paths64& open_paths)
  {
#ifndef USINGZ
    if (sweep_done_)
    {
      FlatSweepResult(sweep_, polytree);
      open_paths.clear();
      return;
    }
#endif
    polytree.Clear();
    open_paths.resize(0);
    if (has_open_paths_)
      open_paths.reserve(outrec_list_.size());

    // outrec_list_.size() is not static here because
    // CheckBounds below can indirectly add additional
    // OutRec (via FixOutRecPts & CleanCollinear)
    for (size_t i = 0; i < outrec_list_.size(); ++i)
    {
      OutRec* outrec = outrec_list_[i];
      if (!outrec || !outrec->pts) continue;

      if (outrec->is_open)
      {
        Path64 path;
        if (BuildPath64(outrec->pts, reverse_solution_, true, path))
          open_paths.emplace_back(std::move(path));
        continue;
      }

      if (CheckBounds(outrec))
        RecursiveCheckOwners(outrec, &polytree);
    }
  }

  bool BuildPathD(OutPt* op, bool reverse, bool isOpen, PathD& path, double inv_scale)
  {
    if (!op || op->next == op || (!isOpen && op->next == op->prev))
      return false;

    path.resize(0);
    path.reserve(PointCount(op));
    Point64 lastPt;
    OutPt* op2;
    if (reverse)
    {
      lastPt = op->pt;
      op2 = op->prev;
    }
    else
    {
      op = op->next;
      lastPt = op->pt;
      op2 = op->next;
    }
#ifdef USINGZ
    path.emplace_back(lastPt.x * inv_scale, lastPt.y * inv_scale, lastPt.z);
#else
    path.emplace_back(lastPt.x * inv_scale, lastPt.y * inv_scale);
#endif

    while (op2 != op)
    {
      if (op2->pt != lastPt)
      {
        lastPt = op2->pt;
#ifdef USINGZ
        path.emplace_back(lastPt.x * inv_scale, lastPt.y * inv_scale, lastPt.z);
#else
        path.emplace_back(lastPt.x * inv_scale, lastPt.y * inv_scale);
#endif

      }
      if (reverse)
        op2 = op2->prev;
      else
        op2 = op2->next;
    }
    if (path.size() == 3 && IsVerySmallTriangle(*op2)) return false;
    return true;
  }

  void ClipperD::BuildPathsD(PathsD& solutionClosed, PathsD* solutionOpen)
  {
    solutionClosed.resize(0);
    solutionClosed.reserve(outrec_list_.size());
    if (solutionOpen)
    {
      solutionOpen->resize(0);
      solutionOpen->reserve(outrec_list_.size());
    }

    // outrec_list_.size() is not static here because
    // CleanCollinear below can indirectly add additional
    // OutRec (via FixOutRecPts)
    for (std::size_t i = 0; i < outrec_list_.size(); ++i)
    {
      OutRec* outrec = outrec_list_[i];
      if (outrec->pts == nullptr) continue;

      PathD path;
      if (solutionOpen && outrec->is_open)
      {
        if (BuildPathD(outrec->pts, reverse_solution_, true, path, invScale_))
          solutionOpen->emplace_back(std::move(path));
      }
      else
      {
        CleanCollinear(outrec);
        //closed paths should always return a Positive orientation
        if (BuildPathD(outrec->pts, reverse_solution_, false, path, invScale_))
          solutionClosed.emplace_back(std::move(path));
      }
    }
  }

  void ClipperD::BuildTreeD(PolyPathD& polytree, PathsD& open_paths)
  {
    polytree.Clear();
    open_paths.resize(0);
    if (has_open_paths_)
      open_paths.reserve(outrec_list_.size());

    // outrec_list_.size() is not static here because
    // BuildPathD below can indirectly add additional OutRec //#607
    for (size_t i = 0; i < outrec_list_.size(); ++i)
    {
      OutRec* outrec = outrec_list_[i];
      if (!outrec || !outrec->pts) continue;
      if (outrec->is_open)
      {
        PathD path;
        if (BuildPathD(outrec->pts, reverse_solution_, true, path, invScale_))
          open_paths.emplace_back(std::move(path));
        continue;
      }

      if (CheckBounds(outrec))
        RecursiveCheckOwners(outrec, &polytree);
    }
  }

}  // namespace clipper2lib
