//Copyright (c) 2020 Ultimaker B.V.
//CuraEngine is released under the terms of the AGPLv3 or higher.

#ifndef SKELETAL_TRAPEZOIDATION_H
#define SKELETAL_TRAPEZOIDATION_H

#include <boost/polygon/voronoi.hpp>
#include <ankerl/unordered_dense.h>
#include <deque>
#include <memory>
#include <utility>
#include <list>
#include <vector>

#include "utils/PolygonsSegmentIndex.hpp"
#include "utils/ExtrusionJunction.hpp"
#include "utils/ExtrusionLine.hpp"
#include "SkeletalTrapezoidationEdge.hpp"
#include "SkeletalTrapezoidationJoint.hpp"
#include "libslic3r/Arachne/BeadingStrategy/BeadingStrategy.hpp"
#include "SkeletalTrapezoidationGraph.hpp"
#include "../Geometry/Voronoi.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/libslic3r.h"

namespace Slic3r::Arachne {

using VD = Slic3r::Geometry::VoronoiDiagram;

struct OutlineDiagram
{
    explicit OutlineDiagram(Polygons outline);
    OutlineDiagram(const OutlineDiagram&) = delete;
    OutlineDiagram& operator=(const OutlineDiagram&) = delete;

    const Polygons                   outline;
    std::vector<PolygonsSegmentIndex> segments;
    VD                               voronoi;
};

class SkeletalTrapezoidation
{
    using graph_t = SkeletalTrapezoidationGraph;
    using edge_t = STHalfEdge;
    using node_t = STHalfEdgeNode;
    using Beading = BeadingStrategy::Beading;
    using BeadingPropagation = SkeletalTrapezoidationJoint::BeadingPropagation;
    using TransitionMiddle = SkeletalTrapezoidationEdge::TransitionMiddle;
    using TransitionEnd = SkeletalTrapezoidationEdge::TransitionEnd;

    using NodeBeadings = std::deque<BeadingPropagation, GraphAllocator<BeadingPropagation>>;

    double  transitioning_angle;
    coord_t discretization_step_size;
    coord_t transition_filter_dist;
    coord_t allowed_filter_deviation;
    coord_t beading_propagation_transition_dist;
    inline coord_t central_filter_dist() { return scaled<coord_t>(0.02); }
    inline coord_t snap_dist() { return scaled<coord_t>(0.02); }

    const BeadingStrategy& beading_strategy;

public:
    using Segment  = PolygonsSegmentIndex;
    using NodeSet  = ankerl::unordered_dense::set<node_t*>;

    SkeletalTrapezoidation(const OutlineDiagram& diagram,
                           const BeadingStrategy& beading_strategy,
                           double transitioning_angle
    , coord_t discretization_step_size
    , coord_t transition_filter_dist
    , coord_t allowed_filter_deviation
    , coord_t beading_propagation_transition_dist);

    graph_t graph;

    void generateToolpaths(std::vector<VariableWidthLines> &generated_toolpaths, bool filter_outermost_central_edges = false);

#ifdef ARACHNE_DEBUG
    Polygons outline;
#endif

protected:
    struct TransitionMidRef
    {
        edge_t* edge;
        std::list<TransitionMiddle>::iterator transition_it;
        TransitionMidRef(edge_t* edge, std::list<TransitionMiddle>::iterator transition_it)
            : edge(edge)
            , transition_it(transition_it)
        {}
    };

    void constructFromDiagram(const OutlineDiagram& diagram);

    const VD::edge_type   *first_vd_edge = nullptr;
    const VD::vertex_type *first_vd_node = nullptr;
    std::vector<edge_t *>  vd_edge_to_he_edge;
    std::vector<node_t *>  vd_node_to_he_node;
    node_t &makeNode(const VD::vertex_type &vd_node, Point p);
    std::vector<VariableWidthLines> *p_generated_toolpaths;
    std::deque<std::list<TransitionMiddle>> edge_transitions;
    std::deque<std::list<TransitionEnd>> edge_transition_ends;

    static bool comes_first(const edge_t* l, const edge_t* r) { return l->data.rank < r->data.rank; }

    std::vector<edge_t*> central_edges;
    std::vector<edge_t*> newly_central_edges;
    std::vector<edge_t*> transition_edges;
    std::vector<edge_t*> ended_edges;
    std::vector<edge_t*> unprocessed_quad_starts;

    void transferEdge(const Point &from, const Point &to, const VD::edge_type &vd_edge, edge_t *&prev_edge, const Point &start_source_point, const Point &end_source_point, const std::vector<Segment> &segments);

    Points discretize(const VD::edge_type& segment, const std::vector<Segment>& segments);

    void separatePointyQuadEndNodes();


    void updateIsCentral(bool filter_outermost);
    void filterOuterCentral();

    void updateBeadCount();

    void filterNoncentralRegions();

    bool filterNoncentralRegions(edge_t* to_edge, coord_t bead_count, coord_t traveled_dist, coord_t max_dist);

    void generateTransitionMids();

    void filterTransitionMids();

    std::list<TransitionMidRef> dissolveNearbyTransitions(edge_t* edge_to_start, TransitionMiddle& origin_transition, coord_t traveled_dist, coord_t max_dist, bool going_up);

    void dissolveBeadCountRegion(edge_t* edge_to_start, coord_t from_bead_count, coord_t to_bead_count);

    bool filterEndOfCentralTransition(edge_t* edge_to_start, coord_t traveled_dist, coord_t max_dist, coord_t replacing_bead_count);

    void generateAllTransitionEnds();

    void applyTransitions();

    void generateTransitioningRibs();

    void generateTransitionEnds(edge_t& edge, coord_t mid_R, coord_t transition_lower_bead_count);

    bool generateTransitionEnd(edge_t& edge, coord_t start_pos, coord_t end_pos, coord_t transition_half_length, double start_rest, double end_rest, coord_t transition_lower_bead_count);

    bool isGoingDown(edge_t* outgoing, coord_t traveled_dist, coord_t transition_half_length, coord_t lower_bead_count) const;

    bool isEndOfCentral(const edge_t& edge) const;

    void generateExtraRibs();

    void generateSegments();

    edge_t* getQuadMaxRedgeTo(edge_t* quad_start_edge);

    void propagateBeadingsUpward(std::vector<edge_t*>& upward_quad_mids, NodeBeadings& node_beadings);

    void propagateBeadingsDownward(std::vector<edge_t*>& upward_quad_mids, NodeBeadings& node_beadings);

    void propagateBeadingsDownward(edge_t* edge_to_peak, NodeBeadings& node_beadings);

    static Beading interpolate(const Beading& left, double ratio_left_to_whole, const Beading& right, coord_t switching_radius);

    static Beading interpolate(const Beading& left, double ratio_left_to_whole, const Beading& right);

    BeadingPropagation *getOrCreateBeading(node_t* node, NodeBeadings& node_beadings);

    BeadingPropagation *getNearestBeading(node_t* node, coord_t max_dist);

    void generateJunctions(NodeBeadings& node_beadings, GraphMemory& memory);

    void addToolpathSegment(const ExtrusionJunction& from, const ExtrusionJunction& to, bool is_odd, bool force_new_path, bool from_is_3way, bool to_is_3way);

    void connectJunctions();

    void generateLocalMaximaSingleBeads();
};

}
#endif
