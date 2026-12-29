  static SEAM_TREE_TARGET SEAM_TREE_INLINE unsigned candidates(const Leaf &leaf, const SEAM_TREE_LANES *origin, const SEAM_TREE_LANES *ray, float best) {
    using V = SEAM_TREE_LANES;
    const V e1[3] = { V::load(leaf.edge1[0]), V::load(leaf.edge1[1]), V::load(leaf.edge1[2]) };
    const V e2[3] = { V::load(leaf.edge2[0]), V::load(leaf.edge2[1]), V::load(leaf.edge2[2]) };
    const V to[3] = { origin[0] - V::load(leaf.vertex[0]), origin[1] - V::load(leaf.vertex[1]), origin[2] - V::load(leaf.vertex[2]) };
    const V p[3] = { ray[1] * e2[2] - ray[2] * e2[1], ray[2] * e2[0] - ray[0] * e2[2], ray[0] * e2[1] - ray[1] * e2[0] };
    const V q[3] = { to[1] * e1[2] - to[2] * e1[1], to[2] * e1[0] - to[0] * e1[2], to[0] * e1[1] - to[1] * e1[0] };
    const V det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    const V u = to[0] * p[0] + to[1] * p[1] + to[2] * p[2];
    const V v = ray[0] * q[0] + ray[1] * q[1] + ray[2] * q[2];
    const V t = e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2];
    const V size = det.abs(), away = to[0].abs() + to[1].abs() + to[2].abs(), area = V::load(leaf.area);
    const V reach = V::load(leaf.reach), relative = V::all(1e-4f), least = V::all(1e-5f);
    const V slack = relative * (away * reach + area) + least, margin = relative * (away + reach) * area + least;
    const V w = det - u - v;
    typename V::Mask outside = (size + slack).below((u.abs() + v.abs() + w.abs()) * V::all(0.99999f) - slack - slack);
    outside = outside | (margin.below(t.abs()) & (t * det).below(V::all(0.f)));
    if (best < std::numeric_limits<float>::infinity()) {
      const V nearest = V::all(best);
      outside = outside | (nearest * size + relative * nearest * area + margin).below(t.abs());
    }
    return ~V::bits(outside) & ((1u << leaf.count) - 1u);
  }

  template<int A, int B, int C, bool Flat>
  SEAM_TREE_TARGET int SEAM_TREE_TRACE(const View &view, const Vec3f &dir) const {
    using V = SEAM_TREE_LANES;
    constexpr float slack = 1.000001f;
    const float o[3] = { view.origin.x(), view.origin.y(), view.origin.z() }, d[3] = { dir.x(), dir.y(), dir.z() };
    const float inv[3] = { 1.f / d[0], 1.f / d[1], 1.f / d[2] };
    const V origin[3] = { V::all(o[0]), V::all(o[1]), V::all(o[2]) }, ray[3] = { V::all(d[0]), V::all(d[1]), V::all(d[2]) };
    const V inverse[3] = { V::all(inv[0]), V::all(inv[1]), V::all(inv[2]) };
    const V slacks = V::all(slack), zero = V::all(0.f);
    const int near_side[3] = { d[0] < 0.f, d[1] < 0.f, d[2] < 0.f };

    Best best;
    struct Entry { float t; int node; };
    Entry stack[width * max_groups + 2 * (width - 1) * max_depth + width];
    int top = 0;
    size_t group = 0;
    const Node *next = view.groups.data();
    for (;;) {
      const Node &node = *next;
      V enter = ((V::load(node.side[near_side[A]][A]) - origin[A]) * inverse[A]).max((V::load(node.side[near_side[B]][B]) - origin[B]) * inverse[B]);
      V leave = ((V::load(node.side[1 - near_side[A]][A]) - origin[A]) * inverse[A]).min((V::load(node.side[1 - near_side[B]][B]) - origin[B]) * inverse[B]);
      if constexpr (!Flat) {
        enter = enter.max((V::load(node.side[near_side[C]][C]) - origin[C]) * inverse[C]);
        leave = leave.min((V::load(node.side[1 - near_side[C]][C]) - origin[C]) * inverse[C]);
      }
      typename V::Mask inside = zero.below(leave) & ~(leave * slacks).below(enter) & ~V::all(best.limit).below(enter);
      if constexpr (Flat)
        inside = inside & ~origin[C].below(V::load(node.side[0][C])) & ~V::load(node.side[1][C]).below(origin[C]);
      unsigned open = V::bits(inside);
      if (open != 0) {
        float entered[width];
        enter.store(entered);
        Entry *const inner = stack + top;
        int inner_count = 0;
        for (; open != 0; open &= open - 1) {
          const int i = lowest_lane(open);
          const float t_enter = entered[i];
          if (t_enter > best.limit)
            continue;
          if (const int child = node.child[i]; child >= 0) {
            int at = inner_count++;
            for (; at > 0 && inner[at - 1].t < t_enter; --at)
              inner[at] = inner[at - 1];
            inner[at] = { t_enter, child };
          } else {
            const Leaf &leaf = m_leaves[~child];
            for (unsigned left = candidates(leaf, origin, ray, best.distance); left != 0; left &= left - 1)
              confirm(leaf.face[lowest_lane(left)], leaf.order[lowest_lane(left)], view.origin, dir, best);
          }
        }
        top += inner_count;
      }
      if (++group < view.groups.size()) {
        next = &view.groups[group];
        continue;
      }
      if (group == view.groups.size())
        sort_far_first(stack, stack + top);
      do {
        if (top == 0)
          return best.face;
        --top;
      } while (stack[top].t > best.limit);
      next = &m_nodes[stack[top].node];
    }
  }

#undef SEAM_TREE_LANES
#undef SEAM_TREE_TARGET
#undef SEAM_TREE_TRACE
