#pragma once

#include <algorithm>
#include <tbb/global_control.h>
#include <tbb/task_arena.h>

namespace Slic3r {

inline int allowed_workers()
{
    return std::min(tbb::this_task_arena::max_concurrency(), int(tbb::global_control::active_value(tbb::global_control::max_allowed_parallelism)));
}

}
