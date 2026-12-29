#ifndef slic3r_LayerWorkQueue_hpp_
#define slic3r_LayerWorkQueue_hpp_

#include "AllowedWorkers.hpp"
#include "Layer.hpp"
#include "PackedLayer.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>
#include <tbb/parallel_for.h>
#include <tbb/task_group.h>

namespace Slic3r {

class LayerWorkQueue
{
    struct Job {
        size_t index;
        size_t points;
    };
    std::vector<Job> jobs;

public:
    template<class Layers> explicit LayerWorkQueue(const Layers &layers) : LayerWorkQueue(layers, layers.size()) {}

    template<class Layers> LayerWorkQueue(const Layers &layers, size_t count)
    {
        jobs.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const Layer &layer = *layers[i];
            jobs.push_back({ i, layer.packed() ? layer.packed()->slice_points : count_points(layer.lslices) });
        }
        std::sort(jobs.begin(), jobs.end(), [](const Job &a, const Job &b) {
            return a.points != b.points ? a.points > b.points : a.index < b.index;
        });
    }

    template<class Process> void run_workers(const Process &worker) const
    {
        const size_t workers = std::min(jobs.size(), size_t(allowed_workers()));
        std::atomic<size_t> next{0};
        const auto take = [&](size_t &index) {
            const size_t job = next.fetch_add(1, std::memory_order_relaxed);
            if (job >= jobs.size() || tbb::is_current_task_group_canceling())
                return false;
            index = jobs[job].index;
            return true;
        };
        tbb::parallel_for(size_t(0), workers, [&](size_t) { worker(take); }, tbb::simple_partitioner());
    }

    template<class Process> void run(const Process &process) const
    {
        run_workers([&](const auto &take) {
            size_t index;
            while (take(index))
                process(index);
        });
    }
};

}

#endif
