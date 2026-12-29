#pragma once
#include "libslic3r/Nonplanar/HeadEnvelope.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/DynamicPrintConfig.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

namespace Slic3r {
struct GCodeProcessorResult;
class ToolKinematics;
struct JointPose;
class Print;

class MaterialColumns
{
public:
    MaterialColumns(const BoundingBoxf &bbox, double pitch);
    void deposit(const Vec3d &a, const Vec3d &b, double width);
    double top_in_rect(const BoundingBoxf &rect) const;
    std::vector<double> tops(const BoundingBoxf &rect, Vec2d &origin, int &nx, double &pitch) const;
    double ceiling() const { return m_ceiling; }
    double clearance(const Vec3d &tip, const Nonplanar::HeadEnvelope &head, std::string *component = nullptr) const;
    double swept_clearance(const Vec3d &a, const Vec3d &b, const Nonplanar::HeadEnvelope &head,
                           std::string *component = nullptr) const;
    struct PreparedBox { Vec3d min, max; bool infinite_x, infinite_y; size_t index; };
    struct PreparedHead
    {
        std::vector<PreparedBox> boxes;
        Vec2d finite_min { Vec2d::Constant(std::numeric_limits<double>::infinity()) };
        Vec2d finite_max { Vec2d::Constant(-std::numeric_limits<double>::infinity()) };
        bool  all_finite = true;
    };
    static PreparedHead prepare(const Nonplanar::HeadEnvelope &head);
    double swept_clearance(const Vec3d &a, const Vec3d &b, const PreparedHead &head, double bound, int *box = nullptr,
                           int hint = -1) const;
    double tilted_clearance(const Vec3d &tip, const Matrix3d &frame, const Nonplanar::HeadEnvelope &head) const;
    static std::vector<MaterialColumns> laid_before(const std::vector<const MaterialColumns *> &runs);
    double tile_bound(const BoundingBoxf &rect) const;
    double tile_bound_raw(double rx0, double ry0, double rx1, double ry1) const;
    bool   tile_exceeds_raw(double rx0, double ry0, double rx1, double ry1, double limit) const;
    size_t tile_count() const { return m_blocks.size(); }
    size_t tile_bytes() const { return size_t(m_tile) * size_t(m_tile + 1) * sizeof(double); }
    template<class Fn> void visit_tiles(const Vec3d &a, const Vec3d &b, double width, Fn fn) const
    {
        const double r = 0.5 * std::max(0., width);
        int x0, y0, x1, y1;
        cells_raw(std::min(a.x(), b.x()) - r, std::min(a.y(), b.y()) - r, std::max(a.x(), b.x()) + r, std::max(a.y(), b.y()) + r, x0, y0, x1, y1);
        if (x0 >= x1 || y0 >= y1) return;
        const int ty0 = m_tile_shift >= 0 ? (y0 >> m_tile_shift) : (y0 / m_tile);
        const int ty1 = m_tile_shift >= 0 ? ((y1 - 1) >> m_tile_shift) : ((y1 - 1) / m_tile);
        const int tx0 = m_tile_shift >= 0 ? (x0 >> m_tile_shift) : (x0 / m_tile);
        const int tx1 = m_tile_shift >= 0 ? ((x1 - 1) >> m_tile_shift) : ((x1 - 1) / m_tile);
        for (int ty = ty0; ty <= ty1; ++ty)
            for (int tx = tx0; tx <= tx1; ++tx) fn(size_t(ty) * m_tx + tx);
    }
private:
    inline void cells_raw(double rx0, double ry0, double rx1, double ry1, int &x0, int &y0, int &x1, int &y1) const
    {
        auto bound = [&](double value, double origin, int count, bool upper) {
            const double cell = m_pitch_pow2 ? (value - origin) * m_inv_pitch : (value - origin) / m_pitch;
            return cell < 0. ? 0 : cell >= double(count) ? count : int(cell) + int(upper);
        };
        x0 = bound(rx0, m_bbox.min.x(), m_nx, false);
        y0 = bound(ry0, m_bbox.min.y(), m_ny, false);
        x1 = bound(rx1, m_bbox.min.x(), m_nx, true);
        y1 = bound(ry1, m_bbox.min.y(), m_ny, true);
    }
    void cells(const BoundingBoxf &rect, int &x0, int &y0, int &x1, int &y1) const;
    double cell_top(int x, int y) const
    {
        const size_t t = m_tile_shift >= 0
            ? (size_t(y >> m_tile_shift) * m_tx + size_t(x >> m_tile_shift))
            : (size_t(y / m_tile) * m_tx + size_t(x / m_tile));
        const double *block = m_ptrs[t];
        if (!block) return -std::numeric_limits<double>::infinity();
        const size_t ry = m_tile_shift >= 0 ? size_t(y & m_tile_mask) : size_t(y % m_tile);
        const size_t rx = m_tile_shift >= 0 ? size_t(x & m_tile_mask) : size_t(x % m_tile);
        return block[ry * size_t(m_tile) + rx];
    }
    double top_above(const BoundingBoxf &rect, double floor) const;
    double top_above_raw(double rx0, double ry0, double rx1, double ry1, double floor) const;
    std::vector<double> &writable(size_t t);
    BoundingBoxf m_bbox;
    double m_pitch;
    double m_inv_pitch = 0.;
    bool   m_pitch_pow2 = false;
    int m_nx, m_ny, m_tile, m_tx;
    int m_tile_shift = -1, m_tile_mask = 0;
    std::vector<double> m_tiles;
    std::vector<std::shared_ptr<std::vector<double>>> m_blocks;
    std::vector<const double *> m_ptrs;
    double m_ceiling = -std::numeric_limits<double>::infinity();
};

double safe_travel_z(const MaterialColumns &columns, const Nonplanar::HeadEnvelope &head,
                     const Vec2d &a, const Vec2d &b, double hop, bool nozzle_only = false);
enum class ClearanceHitClass { Body, Cone, Land };
struct ClearanceHit
{
    size_t move_id = 0;
    unsigned int gcode_line = 0;
    std::string component;
    ClearanceHitClass cls = ClearanceHitClass::Body;
    double penetration = 0.;
    Vec3d tip { Vec3d::Zero() };
    unsigned int layer = 0;
    uint32_t struck_move = uint32_t(-1);
    bool duct = false;
};
struct ClearanceParams
{
    Nonplanar::HeadEnvelope head;
    double pitch = 0.25;
    double sweep = 0.25;
    double bead_eps = 0.05;
    bool contact_bar = false;
    double cone_tolerance = 0.05;
};
struct ClearanceReport
{
    bool ran = false;
    size_t hit_moves = 0;
    size_t machine_hit_moves = 0;
    size_t tolerated_moves = 0;
    size_t cone_graze_moves = 0;
    bool   clearance_override = false;
    size_t duct_graze_moves   = 0;
    size_t duct_moves         = 0;
    double max_contact = 0.;
    size_t land_strict_moves = 0;
    size_t hit_land_moves = 0, hit_cone_moves = 0, hit_body_moves = 0, hit_travel_moves = 0, hit_extrusion_moves = 0;
    double min_clearance = std::numeric_limits<double>::infinity();
    std::vector<float> per_move;
    std::vector<ClearanceHit> worst;
    std::vector<std::string> omissions;
    bool passed() const { return ran && hit_moves == 0; }
};
ClearanceReport verify_clearance(const GCodeProcessorResult &result, const ClearanceParams &params,
                                 const ToolKinematics &kinematics,
                                 const std::function<void()> &throw_if_canceled = {});
class ClearanceMemo
{
public:
    ClearanceReport verify(const GCodeProcessorResult &result, const ClearanceParams &params, const ToolKinematics &kinematics,
                           const std::function<void()> &throw_if_canceled = {});
private:
    using MoveKey = std::array<uint32_t, 9>;
    static void fingerprint(const GCodeProcessorResult &result, std::vector<MoveKey> &moves, std::vector<std::array<uint64_t, 5>> &joints);
    struct Checked
    {
        ClearanceParams params;
        std::type_index kinematics;
        ClearanceReport report;
    };
    std::vector<Checked>                 m_checked;
    std::vector<MoveKey>                 m_moves, m_scratch_moves;
    std::vector<std::array<uint64_t, 5>> m_joints, m_scratch_joints;
    std::vector<unsigned char>           m_states, m_scratch_states;
};
class TableGuard
{
public:
    TableGuard(const Nonplanar::HeadEnvelope &head, const ToolKinematics &kinematics);
    ~TableGuard();
    bool   empty() const;
    double clearance(const JointPose &joints) const;
private:
    struct Data;
    std::unique_ptr<Data>  m_data;
    const ToolKinematics  &m_kinematics;
    double                 m_margin;
};
void mark_clearance_override(const Print &print, GCodeProcessorResult &result);
void check_export_clearance(Print &print, GCodeProcessorResult &result);

NonplanarMode print_clearance_mode(const Print &print);
ClearanceParams clearance_params(const PrintConfig &config, NonplanarMode mode, bool contact_bar);
}
