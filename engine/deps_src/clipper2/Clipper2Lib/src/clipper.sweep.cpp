#include "clipper2/clipper.h"
#include <cstdlib>

#ifdef PANCAKE_X86_ASM
#include "asmclip.h"
#ifdef __linux__
#include <sys/resource.h>
#endif

namespace Clipper2Lib {

  static_assert(sizeof(PathView64) == sizeof(AsmclipView) && sizeof(Point64) == 2 * sizeof(int64_t));

  static const AsmclipResult& ResultOf(const void* sweep) { return *static_cast<const AsmclipResult*>(sweep); }
  static uint32_t* BusyFlag(void* sweep) { return &static_cast<AsmclipResult*>(sweep)->busy; }

  struct SweepSlots {
    void* slots[2] = {};

    void* Take()
    {
      for (void*& slot : slots)
      {
        if (!slot && !(slot = asmclip_create())) return nullptr;
        if (__atomic_load_n(BusyFlag(slot), __ATOMIC_ACQUIRE)) continue;
        *BusyFlag(slot) = 1;
        return slot;
      }
      return nullptr;
    }

    ~SweepSlots()
    {
      for (void* slot : slots)
        if (slot && !__atomic_load_n(BusyFlag(slot), __ATOMIC_ACQUIRE)) asmclip_destroy(slot);
    }
  };

  static thread_local SweepSlots sweep_slots;

  static void Give(void* sweep)
  {
    asmclip_trim(sweep);
    __atomic_store_n(BusyFlag(sweep), 0, __ATOMIC_RELEASE);
  }

  struct SweepLease {
    void* sweep = sweep_slots.Take();
    ~SweepLease() { if (sweep) Give(sweep); }
  };

  bool FlatSweepReady()
  {
    static const bool ready = [] {
#ifdef __linux__
      struct rlimit rl {};
      if (getrlimit(RLIMIT_AS, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) return false;
#endif
      return !std::getenv("PANCAKE_DISABLE_ASMCLIP") && __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq") &&
        __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("bmi") &&
        __builtin_cpu_supports("bmi2") && __builtin_cpu_supports("lzcnt") && __builtin_cpu_supports("popcnt");
    }();
    return ready;
  }

  void FlatSweepResult(const void* sweep, Paths64& closed, Paths64* open)
  {
    const AsmclipResult& result = ResultOf(sweep);
    closed.clear();
    if (open) open->clear();
    Paths64& paths = result.open ? *open : closed;
    const Point64* points = reinterpret_cast<const Point64*>(result.xy);
    paths.reserve(result.path_count);
    for (uint32_t i = 0; i < result.path_count; ++i)
    {
      paths.emplace_back(points, points + result.counts[i]);
      points += result.counts[i];
    }
  }

  void FlatSweepResult(const void* sweep, void* ctx, Clipper64::AllocPath64Fn alloc_fn,
    Clipper64::FinishPath64Fn finish_fn, bool include_open)
  {
    const AsmclipResult& result = ResultOf(sweep);
    if (result.open && !include_open) return;
    const int64_t* xy = result.xy;
    for (uint32_t i = 0; i < result.path_count; ++i)
    {
      const size_t count = result.counts[i];
      std::copy(xy, xy + 2 * count, alloc_fn(ctx, count, result.open));
      finish_fn(ctx, count, result.open);
      xy += 2 * count;
    }
  }

  void FlatSweepResult(const void* sweep, PolyTree64& tree)
  {
    const AsmclipResult& result = ResultOf(sweep);
    tree.Clear();
    std::vector<const Point64*> starts(result.path_count);
    const Point64* points = reinterpret_cast<const Point64*>(result.xy);
    for (uint32_t i = 0; i < result.path_count; ++i)
    {
      starts[i] = points;
      points += result.counts[i];
    }
    std::vector<PolyPath*> parents(result.node_count + 1);
    parents[0] = &tree;
    for (uint32_t i = 0; i < result.node_count; ++i)
    {
      const AsmclipNode& node = result.nodes[i];
      parents[i + 1] = parents[node.parent]->AddChild(Path64(starts[node.path], starts[node.path] + result.counts[node.path]));
    }
  }

  bool FlatSweepOffset(const Paths64& paths, double delta, double miter_limit, bool preserve_collinear,
    bool reverse_solution, Paths64* solution, PolyTree64* solution_tree)
  {
    if (!FlatSweepReady()) return false;
    const SweepLease lease;
    void* const sweep = lease.sweep;
    if (!sweep) return false;
    thread_local std::vector<AsmclipView> views;
    views.clear();
    for (const Path64& path : paths) views.push_back({ path.empty() ? nullptr : &path.data()->x, path.size() });
    const AsmclipRequest request{ views.data(), views.size(), delta, miter_limit, 0, 0, reverse_solution, preserve_collinear, solution_tree != nullptr, 0 };
    const bool done = asmclip_offset(sweep, &request) != ASMCLIP_CAPACITY;
    if (done && solution_tree) FlatSweepResult(sweep, *solution_tree);
    else if (done) FlatSweepResult(sweep, *solution, nullptr);
    if (views.capacity() > 4096) std::vector<AsmclipView>().swap(views);
    return done;
  }

  bool ClipperBase::SweepAdd(const PathView64* paths, size_t path_count, PathType polytype, bool is_open)
  {
    if (sweep_off_ || !sweep_allowed_) return false;
    if (!sweep_)
    {
      if (!FlatSweepReady() || !minima_list_.empty() || !(sweep_ = sweep_slots.Take()))
      {
        sweep_off_ = true;
        return false;
      }
      asmclip_begin(sweep_);
    }
    const uint32_t type = polytype == PathType::Clip ? ASMCLIP_CLIP : is_open ? ASMCLIP_OPEN : ASMCLIP_SUBJECT;
    const uint32_t loaded = ResultOf(sweep_).load_count;
    if (asmclip_add(sweep_, reinterpret_cast<const AsmclipView*>(paths), path_count, type) == ASMCLIP_OK)
    {
      sweep_types_ |= 1u << type;
      return true;
    }
    static_cast<AsmclipResult*>(sweep_)->load_count = loaded;
    SweepToLists();
    return false;
  }

  bool ClipperBase::SweepAdd(const Paths64& paths, PathType polytype, bool is_open)
  {
    if (sweep_off_ || !sweep_allowed_) return false;
    thread_local std::vector<PathView64> views;
    views.clear();
    for (const Path64& path : paths) views.push_back({ path.empty() ? nullptr : &path.data()->x, path.size() });
    const bool added = SweepAdd(views.data(), views.size(), polytype, is_open);
    if (views.capacity() > 4096) std::vector<PathView64>().swap(views);
    return added;
  }

  void ClipperBase::SweepToLists()
  {
    void* const sweep = sweep_;
    sweep_ = nullptr;
    sweep_off_ = true;
    sweep_types_ = 0;
    if (!sweep) return;
    const AsmclipResult& result = ResultOf(sweep);
    for (uint32_t i = 0; i < result.load_count; ++i)
    {
      const AsmclipLoad& load = result.loads[i];
      const bool is_open = load.type == ASMCLIP_OPEN;
      const PathView64 view{ reinterpret_cast<const int64_t*>(static_cast<const char*>(sweep) + load.at), load.count + !is_open };
      AddPaths64View(&view, 1, load.type == ASMCLIP_CLIP ? PathType::Clip : PathType::Subject, is_open);
    }
    Give(sweep);
  }

  bool ClipperBase::ExecuteOnLists()
  {
    sweep_done_ = false;
    SweepToLists();
    return ExecuteInternal(cliptype_, fillrule_, using_polytree_);
  }

  void ClipperBase::SweepRelease()
  {
    if (sweep_) Give(sweep_);
    sweep_ = nullptr;
    sweep_types_ = 0;
    sweep_off_ = sweep_done_ = false;
  }

  bool ClipperBase::SweepExecute(ClipType ct, FillRule fr, bool tree)
  {
    sweep_done_ = false;
    if (!sweep_ || ct == ClipType::NoClip) return false;
    const bool open = sweep_types_ & (1u << ASMCLIP_OPEN);
    int status = ASMCLIP_CAPACITY;
    if (!open || (!tree && fr == FillRule::NonZero && (ct == ClipType::Intersection || ct == ClipType::Difference) &&
      !(sweep_types_ & (1u << ASMCLIP_SUBJECT))))
    {
      const uint32_t op = ct == ClipType::Union ? 0 : ct == ClipType::Difference ? 1 : ct == ClipType::Intersection ? 2 : 3;
      const AsmclipRequest request{ nullptr, 0, 0, 0, op, uint32_t(fr), reverse_solution_, preserve_collinear_, tree, open };
      status = asmclip_run(sweep_, &request);
    }
    if (status == ASMCLIP_CAPACITY)
    {
      SweepToLists();
      return false;
    }
    succeeded_ = status == ASMCLIP_OK;
    sweep_done_ = true;
    return true;
  }

}
#else

namespace Clipper2Lib {
  bool FlatSweepReady() { return false; }
  void FlatSweepResult(const void*, Paths64&, Paths64*) {}
  void FlatSweepResult(const void*, void*, Clipper64::AllocPath64Fn, Clipper64::FinishPath64Fn, bool) {}
  void FlatSweepResult(const void*, PolyTree64&) {}
  bool FlatSweepOffset(const Paths64&, double, double, bool, bool, Paths64*, PolyTree64*) { return false; }
  bool ClipperBase::SweepAdd(const PathView64*, size_t, PathType, bool) { return false; }
  bool ClipperBase::SweepAdd(const Paths64&, PathType, bool) { return false; }
  bool ClipperBase::SweepExecute(ClipType, FillRule, bool) { return false; }
  void ClipperBase::SweepToLists() {}
  bool ClipperBase::ExecuteOnLists() { return false; }
  void ClipperBase::SweepRelease() {}
}
#endif
