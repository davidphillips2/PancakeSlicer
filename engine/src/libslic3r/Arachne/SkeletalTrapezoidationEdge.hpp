//Copyright (c) 2021 Ultimaker B.V.
//CuraEngine is released under the terms of the AGPLv3 or higher.

#ifndef SKELETAL_TRAPEZOIDATION_EDGE_H
#define SKELETAL_TRAPEZOIDATION_EDGE_H

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <list>
#include <vector>

#include "libslic3r/libslic3r.h"
#include "utils/ExtrusionJunction.hpp"

namespace Slic3r::Arachne
{

class SkeletalTrapezoidationEdge
{
private:
    enum class Central : int8_t { UNKNOWN = -1, NO, YES };

public:
    struct TransitionMiddle
    {
        coord_t pos;
        int lower_bead_count;
        coord_t feature_radius;
        TransitionMiddle(coord_t pos, int lower_bead_count, coord_t feature_radius)
            : pos(pos), lower_bead_count(lower_bead_count)
            , feature_radius(feature_radius)
        {}
    };

    struct TransitionEnd
    {
        coord_t pos;
        int lower_bead_count;
        bool is_lower_end;
        TransitionEnd(coord_t pos, int lower_bead_count, bool is_lower_end)
            : pos(pos), lower_bead_count(lower_bead_count), is_lower_end(is_lower_end)
        {}
    };

    enum class EdgeType : uint8_t
    {
        NORMAL = 0,
        EXTRA_VD = 1,
        TRANSITION_END = 2
    };

    SkeletalTrapezoidationEdge() : SkeletalTrapezoidationEdge(EdgeType::NORMAL) {}
    SkeletalTrapezoidationEdge(const EdgeType &type) : transitions(nullptr), transition_ends(nullptr), type(type) {}

    bool isCentral() const
    {
        assert(is_central != Central::UNKNOWN);
        return is_central == Central::YES;
    }
    void setIsCentral(bool b)
    {
        is_central = b ? Central::YES : Central::NO;
    }
    bool centralIsSet() const
    {
        return is_central != Central::UNKNOWN;
    }

    bool hasTransitions(bool ignore_empty = false) const
    {
        return transitions != nullptr && (ignore_empty || ! transitions->empty());
    }
    void setTransitions(std::list<TransitionMiddle> &storage)
    {
        transitions = &storage;
    }
    std::list<TransitionMiddle> *getTransitions()
    {
        return transitions;
    }

    bool hasTransitionEnds(bool ignore_empty = false) const
    {
        return transition_ends != nullptr && (ignore_empty || ! transition_ends->empty());
    }
    void setTransitionEnds(std::list<TransitionEnd> &storage)
    {
        transition_ends = &storage;
    }
    std::list<TransitionEnd> *getTransitionEnds()
    {
        return transition_ends;
    }

    void startConnecting()
    {
        queued_at = NotQueued;
        extrusion_junctions = nullptr;
        passed_odd = false;
    }

    void setExtrusionJunctions(StoredJunctions *storage)
    {
        extrusion_junctions = storage;
    }
    LineJunctions getExtrusionJunctions() const
    {
        return extrusion_junctions != nullptr ? extrusion_junctions->view() : LineJunctions();
    }

    static constexpr size_t NotQueued = std::numeric_limits<size_t>::max();

private:
    union
    {
        std::list<TransitionMiddle> *transitions;
        size_t queued_at;
    };
    union
    {
        std::list<TransitionEnd> *transition_ends;
        StoredJunctions *extrusion_junctions;
    };
    Central is_central = Central::UNKNOWN;

public:
    EdgeType type;
    bool passed_odd = false;
    bool collapsed = false;
    uint32_t rank = 0;

    size_t queuedAt() const { return queued_at; }
    void setQueuedAt(size_t at) { queued_at = at; }
};

}
#endif
