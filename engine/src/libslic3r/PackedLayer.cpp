#include "PackedLayer.hpp"

#include "ExtrusionEntityCollection.hpp"
#include "Layer.hpp"

#include <boost/core/bit.hpp>

#include <array>
#include <cstring>
#include <typeinfo>
#include <utility>
#include <vector>

namespace Slic3r {

namespace {

enum class Kind : uint8_t { Path, OrientedPath, MultiPath, Loop, Collection };

template<class T> using WordsOf = std::array<uint32_t, sizeof(T) / sizeof(uint32_t)>;

struct Attributes
{
    double   overhang_degree{ 0 }, mm3_per_mm{ 0 }, smooth_speed{ 0 };
    uint64_t source_layer_id{ 0 }, source_path_id{ 0 };
    float    width{ 0 }, height{ 0 }, contour_base{ 0 }, distance_to_top{ 0 };
    int32_t  infill_rank{ 0 }, source_surface_id{ 0 }, inset_idx{ 0 };
    int8_t   wave_overhang_floor_distance{ 0 };
    uint8_t  role{ 0 };
    uint16_t flags{ 0 };
};
static_assert(sizeof(Attributes) == 5 * 8 + 7 * 4 + 4);

struct SurfaceAttributes
{
    double   thickness{ 0 }, bridge_angle{ 0 };
    uint64_t source_layer_id{ 0 };
    float    distance_to_top{ 0 };
    int32_t  source_surface_id{ 0 }, surface_type{ 0 };
    uint16_t thickness_layers{ 0 }, extra_perimeters{ 0 };
};
static_assert(sizeof(SurfaceAttributes) == 3 * 8 + 4 * 4);

class Writer
{
public:
    std::vector<uint8_t> bytes;

    void number(uint64_t value)
    {
        for (; value >= 0x80; value >>= 7)
            bytes.push_back(uint8_t(value) | 0x80);
        bytes.push_back(uint8_t(value));
    }
    void signed_number(int64_t value) { this->number((uint64_t(value) << 1) ^ uint64_t(value >> 63)); }
    template<class T> void raw(const T &value)
    {
        const auto *begin = reinterpret_cast<const uint8_t *>(&value);
        bytes.insert(bytes.end(), begin, begin + sizeof(T));
    }
    template<class T> void changes(const T &value, WordsOf<T> &last)
    {
        WordsOf<T> words;
        std::memcpy(words.data(), &value, sizeof(words));
        uint32_t mask = 0;
        for (size_t i = 0; i < words.size(); ++i)
            mask |= uint32_t(words[i] != last[i]) << i;
        this->number(mask);
        for (size_t i = 0; i < words.size(); ++i)
            if (mask >> i & 1)
                this->raw(words[i]);
        last = words;
    }
};

class Reader
{
public:
    static constexpr size_t Slack = sizeof(uint64_t);

    explicit Reader(const uint8_t *bytes) : m_at(bytes) {}
    std::pair<int64_t, int64_t> two_signed_numbers()
    {
        uint64_t word;
        std::memcpy(&word, m_at, sizeof(word));
        const uint64_t ends = ~word & high_bits, later_ends = ends & (ends - 1);
        if (ends == 0 || later_ends == 0) {
            const int64_t first = this->signed_number();
            return { first, this->signed_number() };
        }
        const size_t shift = 8 * size_to(ends);
        m_at += size_to(later_ends);
        return { without_sign_bit(joined(word, ends)), without_sign_bit(joined(word >> shift, later_ends >> shift)) };
    }
    uint64_t number()
    {
        uint64_t value = 0;
        for (int shift = 0;; shift += 7) {
            const uint8_t byte = *m_at++;
            value |= uint64_t(byte & 0x7f) << shift;
            if (byte < 0x80)
                return value;
        }
    }
    int64_t signed_number() { return without_sign_bit(this->number()); }
    template<class T> void raw(T &value)
    {
        std::memcpy(&value, m_at, sizeof(T));
        m_at += sizeof(T);
    }
    template<class T> void changes(T &value, WordsOf<T> &last)
    {
        const uint32_t mask = uint32_t(this->number());
        for (size_t i = 0; i < last.size(); ++i)
            if (mask >> i & 1)
                this->raw(last[i]);
        std::memcpy(static_cast<void *>(&value), last.data(), sizeof(T));
    }

private:
    static constexpr uint64_t high_bits = 0x8080808080808080ull;

    static size_t   size_to(uint64_t ends) { return size_t(boost::core::countr_zero(ends)) / 8 + 1; }
    static int64_t  without_sign_bit(uint64_t value) { return int64_t(value >> 1) ^ -int64_t(value & 1); }
    static uint64_t joined(uint64_t word, uint64_t ends)
    {
        word &= (ends ^ (ends - 1)) & ~high_bits;
        word = (word & 0x007f007f007f007full) | (word & 0x7f007f007f007f00ull) >> 1;
        word = (word & 0x00003fff00003fffull) | (word & 0x3fff00003fff0000ull) >> 2;
        return (word & 0x000000000fffffffull) | (word & 0x0fffffff00000000ull) >> 4;
    }

    const uint8_t *m_at;
};

template<class Archive, class Arc> void visit_arc(Archive &archive, Arc &fit)
{
    archive.raw(fit.path_type);
    archive.raw(fit.arc_data.is_arc);
    archive.raw(fit.arc_data.length);
    archive.raw(fit.arc_data.angle_radians);
    archive.raw(fit.arc_data.polar_start_theta);
    archive.raw(fit.arc_data.polar_end_theta);
    archive.raw(fit.arc_data.direction);
    archive.raw(fit.arc_data.radius);
    for (auto *point : { &fit.arc_data.start_point, &fit.arc_data.end_point, &fit.arc_data.center }) {
        archive.raw(point->x());
        archive.raw(point->y());
    }
}

enum Flag { Contoured, Nonplanar, ContinuousTop, Wave, WaveFloor, WavePerimeter, WaveFloorPerimeter, CannotReverse, NoExtrusion };

class Packer
{
public:
    Writer      out;
    BoundingBox extruded_box;
    bool        measures_box{ false };

    bool collection(const ExtrusionEntityCollection &collection)
    {
        out.number(collection.entities.size());
        out.number(uint64_t(collection.no_sort) | uint64_t(collection.can_reverse()) << 1);
        for (const ExtrusionEntity *entity : collection.entities)
            if (!this->entity(*entity))
                return false;
        return true;
    }
    void polygons(const ExPolygons &expolygons)
    {
        out.number(expolygons.size());
        for (const ExPolygon &expolygon : expolygons)
            this->polygon(expolygon);
    }
    void surfaces(const Surfaces &surfaces)
    {
        out.number(surfaces.size());
        for (const Surface &surface : surfaces) {
            SurfaceAttributes attributes;
            attributes.thickness         = surface.thickness;
            attributes.bridge_angle      = surface.bridge_angle;
            attributes.source_layer_id   = surface.source_layer_id;
            attributes.distance_to_top   = surface.distance_to_top;
            attributes.source_surface_id = surface.source_surface_id;
            attributes.surface_type      = int32_t(surface.surface_type);
            attributes.thickness_layers  = surface.thickness_layers;
            attributes.extra_perimeters  = surface.extra_perimeters;
            out.changes(attributes, m_last_surface);
            this->polygon(surface.expolygon);
        }
    }

private:
    WordsOf<Attributes>        m_last_path{};
    WordsOf<SurfaceAttributes> m_last_surface{};
    Point3                     m_point;

    void ring(const Points &points)
    {
        out.number(points.size());
        for (const Point &point : points) {
            out.signed_number(int64_t(point.x()) - int64_t(m_point.x()));
            out.signed_number(int64_t(point.y()) - int64_t(m_point.y()));
            m_point.x() = point.x();
            m_point.y() = point.y();
        }
    }
    void polygon(const ExPolygon &expolygon)
    {
        this->ring(expolygon.contour.points);
        out.number(expolygon.holes.size());
        for (const Polygon &hole : expolygon.holes)
            this->ring(hole.points);
    }
    bool entity(const ExtrusionEntity &entity)
    {
        const std::type_info &type = typeid(entity);
        if (type == typeid(ExtrusionPath) || type == typeid(ExtrusionPathOriented)) {
            out.raw(type == typeid(ExtrusionPath) ? Kind::Path : Kind::OrientedPath);
            this->path(static_cast<const ExtrusionPath &>(entity));
            return true;
        }
        if (type == typeid(ExtrusionMultiPath)) {
            const auto &multipath = static_cast<const ExtrusionMultiPath &>(entity);
            out.raw(Kind::MultiPath);
            out.signed_number(entity.inset_idx);
            out.raw(multipath.can_reverse());
            this->paths(multipath.paths);
            return true;
        }
        if (type == typeid(ExtrusionLoop)) {
            const auto &loop = static_cast<const ExtrusionLoop &>(entity);
            out.raw(Kind::Loop);
            out.signed_number(entity.inset_idx);
            out.raw(loop.loop_role());
            out.raw(loop.print_after_infill);
            out.raw(loop.brick);
            out.raw(loop.brick_raise);
            this->paths(loop.paths);
            const bool measures = std::exchange(measures_box, false);
            this->paths(loop.raised);
            measures_box = measures;
            this->paths(loop.pile);
            return true;
        }
        if (type == typeid(ExtrusionEntityCollection)) {
            out.raw(Kind::Collection);
            out.signed_number(entity.inset_idx);
            return this->collection(static_cast<const ExtrusionEntityCollection &>(entity));
        }
        return false;
    }
    void paths(const ExtrusionPaths &paths)
    {
        out.number(paths.size());
        for (const ExtrusionPath &path : paths)
            this->path(path);
    }
    void path(const ExtrusionPath &path)
    {
        Attributes attributes;
        attributes.overhang_degree              = path.overhang_degree;
        attributes.mm3_per_mm                   = path.mm3_per_mm;
        attributes.smooth_speed                 = path.smooth_speed;
        attributes.source_layer_id              = path.source_layer_id;
        attributes.source_path_id               = path.source_path_id;
        attributes.width                        = path.width;
        attributes.height                       = path.height;
        attributes.contour_base                 = path.contour_base;
        attributes.distance_to_top              = path.distance_to_top;
        attributes.infill_rank                  = path.infill_rank;
        attributes.source_surface_id            = path.source_surface_id;
        attributes.inset_idx                    = path.inset_idx;
        attributes.wave_overhang_floor_distance = path.wave_overhang_floor_distance;
        attributes.role                         = uint8_t(path.role());
        attributes.flags = uint16_t(path.z_contoured << Contoured | path.nonplanar_source << Nonplanar | path.continuous_top << ContinuousTop |
                                    path.wave_overhang << Wave | path.wave_overhang_floor << WaveFloor | path.wave_overhang_perimeter << WavePerimeter |
                                    path.wave_overhang_floor_perimeter << WaveFloorPerimeter | !path.ExtrusionPath::can_reverse() << CannotReverse |
                                    path.is_force_no_extrusion() << NoExtrusion);
        out.changes(attributes, m_last_path);

        const Points3 &points = path.polyline.points;
        bool           level  = true;
        for (const Point3 &point : points)
            level &= point.z() == m_point.z();
        if (measures_box && points.size() > 1 && !path.is_force_no_extrusion())
            for (const Point3 &point : points)
                extruded_box.merge(point.to_point());
        out.number(uint64_t(points.size()) << 2 | uint64_t(level) << 1 | uint64_t(!path.polyline.fitting_result.empty()));
        for (const Point3 &point : points) {
            out.signed_number(int64_t(point.x()) - int64_t(m_point.x()));
            out.signed_number(int64_t(point.y()) - int64_t(m_point.y()));
            if (!level)
                out.signed_number(int64_t(point.z()) - int64_t(m_point.z()));
            m_point = point;
        }
        if (path.polyline.fitting_result.empty())
            return;
        out.number(path.polyline.fitting_result.size());
        for (const PathFittingData &fit : path.polyline.fitting_result) {
            out.number(fit.start_point_index);
            out.number(fit.end_point_index);
            visit_arc(out, fit);
        }
    }
};

class Unpacker
{
public:
    explicit Unpacker(const uint8_t *bytes) : m_in(bytes) {}

    void collection(ExtrusionEntityCollection &collection)
    {
        const size_t   count = size_t(m_in.number());
        const uint64_t flags = m_in.number();
        collection.no_sort   = (flags & 1) != 0;
        if ((flags & 2) == 0)
            collection.set_reverse();
        collection.entities.reserve(count);
        for (size_t i = 0; i < count; ++i)
            collection.entities.push_back(this->entity());
    }
    void polygons(ExPolygons &expolygons)
    {
        expolygons.resize(size_t(m_in.number()));
        for (ExPolygon &expolygon : expolygons)
            this->polygon(expolygon);
    }
    void surfaces(Surfaces &surfaces)
    {
        surfaces.resize(size_t(m_in.number()));
        for (Surface &surface : surfaces) {
            SurfaceAttributes attributes;
            m_in.changes(attributes, m_last_surface);
            surface.thickness         = attributes.thickness;
            surface.bridge_angle      = attributes.bridge_angle;
            surface.source_layer_id   = size_t(attributes.source_layer_id);
            surface.distance_to_top   = attributes.distance_to_top;
            surface.source_surface_id = attributes.source_surface_id;
            surface.surface_type      = SurfaceType(attributes.surface_type);
            surface.thickness_layers  = attributes.thickness_layers;
            surface.extra_perimeters  = attributes.extra_perimeters;
            this->polygon(surface.expolygon);
        }
    }
    Reader &in() { return m_in; }

private:
    Reader m_in;
    WordsOf<Attributes>        m_last_path{};
    WordsOf<SurfaceAttributes> m_last_surface{};
    Point3                     m_point;

    void ring(Points &points)
    {
        points.resize(size_t(m_in.number()));
        Reader  in = m_in;
        int64_t x = m_point.x(), y = m_point.y();
        for (Point &point : points) {
            const auto [dx, dy] = in.two_signed_numbers();
            point.x() = coord_t(x += dx);
            point.y() = coord_t(y += dy);
        }
        m_in    = in;
        m_point = Point3(x, y, int64_t(m_point.z()));
    }
    void polygon(ExPolygon &expolygon)
    {
        this->ring(expolygon.contour.points);
        expolygon.holes.resize(size_t(m_in.number()));
        for (Polygon &hole : expolygon.holes)
            this->ring(hole.points);
    }
    ExtrusionEntity *entity()
    {
        Kind kind;
        m_in.raw(kind);
        switch (kind) {
        case Kind::Path:
        case Kind::OrientedPath: {
            ExtrusionPath *out = kind == Kind::Path ? new ExtrusionPath() : new ExtrusionPathOriented(erNone, 0., 0.f, 0.f);
            this->path(*out);
            return out;
        }
        case Kind::MultiPath: {
            auto *out      = new ExtrusionMultiPath();
            out->inset_idx = int(m_in.signed_number());
            bool can_reverse;
            m_in.raw(can_reverse);
            if (!can_reverse)
                out->set_reverse();
            this->paths(out->paths);
            return out;
        }
        case Kind::Loop: {
            const int         inset_idx = int(m_in.signed_number());
            ExtrusionLoopRole role;
            m_in.raw(role);
            auto *out      = new ExtrusionLoop(role);
            out->inset_idx = inset_idx;
            m_in.raw(out->print_after_infill);
            m_in.raw(out->brick);
            m_in.raw(out->brick_raise);
            this->paths(out->paths);
            this->paths(out->raised);
            this->paths(out->pile);
            return out;
        }
        case Kind::Collection: break;
        }
        auto *out      = new ExtrusionEntityCollection();
        out->inset_idx = int(m_in.signed_number());
        this->collection(*out);
        return out;
    }
    void paths(ExtrusionPaths &paths)
    {
        const size_t count = size_t(m_in.number());
        paths.reserve(count);
        for (size_t i = 0; i < count; ++i)
            this->path(paths.emplace_back());
    }
    void path(ExtrusionPath &path)
    {
        Attributes attributes;
        m_in.changes(attributes, m_last_path);
        path.overhang_degree               = attributes.overhang_degree;
        path.mm3_per_mm                    = attributes.mm3_per_mm;
        path.smooth_speed                  = attributes.smooth_speed;
        path.source_layer_id               = size_t(attributes.source_layer_id);
        path.source_path_id                = attributes.source_path_id;
        path.width                         = attributes.width;
        path.height                        = attributes.height;
        path.contour_base                  = attributes.contour_base;
        path.distance_to_top               = attributes.distance_to_top;
        path.infill_rank                   = attributes.infill_rank;
        path.source_surface_id             = attributes.source_surface_id;
        path.inset_idx                     = attributes.inset_idx;
        path.wave_overhang_floor_distance  = attributes.wave_overhang_floor_distance;
        path.set_extrusion_role(ExtrusionRole(attributes.role));
        const auto flag                    = [&attributes](Flag flag) { return (attributes.flags >> flag & 1) != 0; };
        path.z_contoured                   = flag(Contoured);
        path.nonplanar_source              = flag(Nonplanar);
        path.continuous_top                = flag(ContinuousTop);
        path.wave_overhang                 = flag(Wave);
        path.wave_overhang_floor           = flag(WaveFloor);
        path.wave_overhang_perimeter       = flag(WavePerimeter);
        path.wave_overhang_floor_perimeter = flag(WaveFloorPerimeter);
        if (flag(CannotReverse))
            path.ExtrusionPath::set_reverse();
        path.set_force_no_extrusion(flag(NoExtrusion));

        const uint64_t shape = m_in.number();
        const bool     level = (shape & 2) != 0;
        path.polyline.points.resize(size_t(shape >> 2));
        Reader  in = m_in;
        int64_t x = m_point.x(), y = m_point.y(), z = m_point.z();
        for (Point3 &point : path.polyline.points) {
            point.x() = coord_t(x += in.signed_number());
            point.y() = coord_t(y += in.signed_number());
            point.z() = coord_t(z += level ? 0 : in.signed_number());
        }
        m_in    = in;
        m_point = Point3(x, y, z);
        if ((shape & 1) == 0)
            return;
        path.polyline.fitting_result.resize(size_t(m_in.number()));
        for (PathFittingData &fit : path.polyline.fitting_result) {
            fit.start_point_index = size_t(m_in.number());
            fit.end_point_index   = size_t(m_in.number());
            visit_arc(m_in, fit);
        }
    }
};

PackedBytes pack_padded(std::vector<uint8_t> &bytes)
{
    bytes.insert(bytes.end(), Reader::Slack, 0);
    return pack_bytes(bytes.data(), bytes.size());
}

}

bool PackedLayer::pack(const Layer &layer)
{
    if (!layer.lslices_before_nonplanar.empty() || !layer.region_slices_before_nonplanar.empty())
        return false;
    Packer walls, infill;
    for (const LayerRegion *region : layer.regions()) {
        walls.measures_box = infill.measures_box = true;
        if (!walls.collection(region->perimeters) || !infill.collection(region->fills))
            return false;
        infill.measures_box = false;
        if (!infill.collection(region->thin_fills))
            return false;
    }
    m_walls      = pack_padded(walls.out.bytes);
    m_infill     = pack_padded(infill.out.bytes);
    extruded_box = walls.extruded_box;
    extruded_box.merge(infill.extruded_box);

    Packer slices;
    slice_points = count_points(layer.lslices);
    slices.polygons(layer.lslices);
    slices.polygons(layer.zaa_flat_tops);
    slices.out.number(layer.lslices_bboxes.size());
    for (const BoundingBox &box : layer.lslices_bboxes) {
        slices.out.raw(box.defined);
        for (const Point *corner : { &box.min, &box.max }) {
            slices.out.raw(corner->x());
            slices.out.raw(corner->y());
        }
    }
    slices.out.number(layer.curled_lines.size());
    for (const CurledLine &line : layer.curled_lines) {
        for (const Point *end : { &line.a, &line.b }) {
            slices.out.raw(end->x());
            slices.out.raw(end->y());
        }
        slices.out.raw(line.curled_height);
    }
    for (const LayerRegion *region : layer.regions()) {
        slices.surfaces(region->slices.surfaces);
        slices.surfaces(region->fill_surfaces.surfaces);
        slices.polygons(region->raw_slices);
    }
    m_slices = pack_padded(slices.out.bytes);
    return true;
}

void PackedLayer::unpack_walls(Layer &layer) const
{
    Unpacker walls(m_walls.get());
    for (LayerRegion *region : layer.regions())
        walls.collection(region->perimeters);
}

void PackedLayer::unpack_infill(Layer &layer) const
{
    Unpacker infill(m_infill.get());
    for (LayerRegion *region : layer.regions()) {
        infill.collection(region->fills);
        infill.collection(region->thin_fills);
    }
}

void PackedLayer::unpack_slices(Layer &layer) const
{
    Unpacker slices(m_slices.get());
    slices.polygons(layer.lslices);
    slices.polygons(layer.zaa_flat_tops);
    layer.lslices_bboxes.resize(size_t(slices.in().number()));
    for (BoundingBox &box : layer.lslices_bboxes) {
        slices.in().raw(box.defined);
        for (Point *corner : { &box.min, &box.max }) {
            slices.in().raw(corner->x());
            slices.in().raw(corner->y());
        }
    }
    layer.curled_lines.resize(size_t(slices.in().number()));
    for (CurledLine &line : layer.curled_lines) {
        for (Point *end : { &line.a, &line.b }) {
            slices.in().raw(end->x());
            slices.in().raw(end->y());
        }
        slices.in().raw(line.curled_height);
    }
    for (LayerRegion *region : layer.regions()) {
        slices.surfaces(region->slices.surfaces);
        slices.surfaces(region->fill_surfaces.surfaces);
        slices.polygons(region->raw_slices);
    }
}

}
