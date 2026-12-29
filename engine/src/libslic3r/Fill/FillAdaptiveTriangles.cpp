#include "FillAdaptiveTriangles.hpp"

#include <algorithm>
#include <cmath>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include "../ClipperUtils.hpp"
#include "../Flow.hpp"
#include "../Layer.hpp"
#include "../Print.hpp"
#include "Fill.hpp"

namespace Slic3r::FillAdaptiveTriangles {

static constexpr double Column    = 1.;
static constexpr double Band      = 1.2;
static constexpr double MaxGap    = 5.;
static constexpr int    MaxLevels = 3;
static constexpr int    Full      = 250;

Field::Field(const PrintObject &object, size_t region_id, const Flow &flow, double angle, const std::function<void()> &throw_if_canceled) : m_angle(angle)
{
    const PrintRegion       &region = object.printing_region(region_id);
    const PrintRegionConfig &config = region.config();
    const int                rows   = std::max(1, config.fill_multiline.value);
    m_width   = rows * flow.width();
    m_spacing = rows * flow.spacing();
    m_center  = object.bounding_box().center();
    if (config.align_infill_direction_to_model) {
        const auto m = object.trafo().matrix();
        m_angle += std::atan2(m(1, 0), m(0, 0));
    }

    const double density = std::max(0.01, 0.01 * config.sparse_infill_density.value);
    double       gap     = 0.;
    int          levels  = 0;
    for (;; ++levels) {
        m_cell = (3. + 0.4 * levels) * m_spacing / density;
        gap    = levels == 0 ? m_cell / 1.5 : m_cell / ((1 << levels) - 1 + Band);
        if (gap <= MaxGap * m_width || levels == MaxLevels)
            break;
    }
    if (levels == 0)
        return;

    const auto &layers = object.layers();
    double      height = 0.;
    for (const Layer *layer : layers)
        height = std::max(height, layer->height);
    double slope = 0.;
    if (config.infill_combination.value) {
        const double nozzle = flow.nozzle_diameter(), limit = config.infill_combination_max_layer_height.get_abs_value(nozzle);
        height = std::max(height, limit > 0. ? std::min(limit, nozzle) : nozzle);
        slope  = 0.45 * m_width / height;
    }
    m_step = std::min(height, 0.45 * m_width);
    double total = 0.;
    for (int level = 0; level < levels; ++level) {
        const double offset = 0.5 * gap * (1 << (levels - 1 - level));
        m_levels.push_back({total, offset});
        total += std::max(0., offset - 0.5 * m_spacing) + 2. * m_step;
    }
    m_unit = total / Full;

    BoundingBox bbox;
    for (Point corner : object.bounding_box().polygon().points) {
        corner -= m_center;
        corner.rotate(-m_angle);
        bbox.merge(corner);
    }
    m_first_line   = int(std::floor(unscaled(bbox.min.y()) / m_cell)) - 1;
    m_lines        = int(std::ceil(unscaled(bbox.max.y()) / m_cell)) + 2 - m_first_line;
    m_first_column = int(std::floor(unscaled(bbox.min.x()) / Column)) - 1;
    m_columns      = int(std::ceil(unscaled(bbox.max.x()) / Column)) + 2 - m_first_column;
    const size_t stride = size_t(m_lines) * m_columns;
    m_z.reserve(layers.size());
    for (const Layer *layer : layers)
        m_z.push_back(layer->print_z);
    m_split.assign(stride * layers.size(), 0);

    std::vector<ExPolygons> sparse(layers.size());
    for (size_t i = 0; i < layers.size(); ++i)
        for (const LayerRegion *layerm : layers[i]->regions())
            for (const Surface &surface : layerm->fill_surfaces.surfaces)
                if (surface.surface_type == stInternal || surface.surface_type == stInternalVoid)
                    sparse[i].push_back(surface.expolygon);

    const int scans = 2 << levels;
    tbb::parallel_for(tbb::blocked_range<size_t>(0, layers.size()), [&](const tbb::blocked_range<size_t> &range) {
        std::vector<std::vector<double>> cuts(size_t(m_lines) * scans);
        for (size_t i = range.begin(); i < range.end(); ++i) {
            throw_if_canceled();
            const double pitch = m_cell / scans, origin = (m_first_line - 0.5) * m_cell + 0.5 * pitch, rim = 0.75 * flow.width();
            ExPolygons   open  = offset2_ex(i + 1 < layers.size() ? diff_ex(sparse[i], sparse[i + 1]) : sparse[i], -float(scale_(rim)), float(scale_(rim + 0.5 * pitch)));
            if (open.empty())
                continue;
            for (auto &cut : cuts)
                cut.clear();
            for (Polygon &polygon : to_polygons(std::move(open))) {
                polygon.translate(-m_center);
                polygon.rotate(-m_angle);
                for (size_t k = 0; k < polygon.points.size(); ++k) {
                    Vec2d a = unscaled(polygon.points[k]), b = unscaled(polygon.points[k + 1 == polygon.points.size() ? 0 : k + 1]);
                    if (a.y() > b.y())
                        std::swap(a, b);
                    const int first = std::max(0, int(std::ceil((a.y() - origin) / pitch)));
                    for (int row = first; row < int(cuts.size()) && origin + row * pitch < b.y(); ++row)
                        cuts[row].push_back(a.x() + (b.x() - a.x()) * (origin + row * pitch - a.y()) / (b.y() - a.y()));
                }
            }
            for (size_t row = 0; row < cuts.size(); ++row) {
                std::vector<double> &cut = cuts[row];
                std::sort(cut.begin(), cut.end());
                uint8_t *out = &m_split[i * stride + row / scans * m_columns];
                for (size_t k = 0; k + 1 < cut.size(); k += 2) {
                    const int from = std::clamp(int(std::floor(cut[k] / Column)) - m_first_column, 0, m_columns - 1);
                    const int to   = std::clamp(int(std::ceil(cut[k + 1] / Column)) - m_first_column, 0, m_columns - 1);
                    std::fill(out + from, out + to + 1, uint8_t(Full));
                }
            }
        }
    });

    const int side = std::max(1, int(Column / m_unit));
    auto fade = [&](size_t to, size_t from, double height) {
        const int drop = std::max(1, int(std::min(height, slope > 0. ? slope * height : 0.45 * m_width) / m_unit));
        for (int line = 0; line < m_lines; ++line) {
            uint8_t       *out = &m_split[to * stride + size_t(line) * m_columns];
            const uint8_t *in  = &m_split[from * stride + size_t(line) * m_columns];
            for (int x = 0; x < m_columns; ++x)
                out[x] = uint8_t(std::max(int(out[x]), int(in[x]) - (to == from ? 0 : drop)));
            for (int x = 1; x < m_columns; ++x)
                out[x] = uint8_t(std::max(int(out[x]), int(out[x - 1]) - side));
            for (int x = m_columns - 2; x >= 0; --x)
                out[x] = uint8_t(std::max(int(out[x]), int(out[x + 1]) - side));
        }
    };
    fade(layers.size() - 1, layers.size() - 1, 0.);
    for (size_t i = layers.size() - 1; i > 0; --i)
        fade(i - 1, i, layers[i]->height);
    throw_if_canceled();
    for (size_t i = 1; i < layers.size(); ++i)
        fade(i, i - 1, layers[i]->height);
}

double Field::grown(const Level &level, double split) const
{
    split -= level.start;
    return split < 0.5 * m_unit ? 0. : std::min(level.offset, 0.5 * m_spacing + std::max(0., split - m_step));
}

double Field::split(size_t layer, int line, int column) const
{
    line -= m_first_line;
    column -= m_first_column;
    if (m_split.empty() || line < 0 || line >= m_lines)
        return 0.;
    return m_unit * m_split[(layer * m_lines + line) * m_columns + std::clamp(column, 0, m_columns - 1)];
}

Polylines Field::lines(double z, const ExPolygon &expolygon) const
{
    BoundingBox bbox;
    for (Point point : expolygon.contour.points) {
        point -= m_center;
        point.rotate(-m_angle);
        bbox.merge(point);
    }
    const double x0 = unscaled(bbox.min.x()), x1 = unscaled(bbox.max.x());
    const int    first = int(std::floor(x0 / Column)) - 1, last = int(std::ceil(x1 / Column)) + 1, columns = last - first + 1;
    const int    line0 = int(std::floor(unscaled(bbox.min.y()) / m_cell)) - 1, line1 = int(std::ceil(unscaled(bbox.max.y()) / m_cell)) + 1;
    size_t       layer = 0;
    if (!m_z.empty()) {
        layer = std::min(size_t(std::lower_bound(m_z.begin(), m_z.end(), z - EPSILON) - m_z.begin()), m_z.size() - 1);
        if (layer > 0 && z - m_z[layer - 1] < m_z[layer] - z)
            --layer;
    }

    Polylines out;
    auto      emit = [&](Polyline &line) {
        if (line.size() > 1) {
            line.simplify(scaled<double>(0.01));
            line.rotate(m_angle);
            line.translate(m_center);
            out.push_back(std::move(line));
        }
        line.clear();
    };

    std::vector<std::vector<double>> reach(size_t(line1 - line0 + 1), std::vector<double>(columns, 0.));
    std::vector<double>              offsets(m_levels.size() * columns);
    Polyline                         line;
    for (int n = line0; n <= line1; ++n) {
        for (int c = 0; c < columns; ++c) {
            const double split = this->split(layer, n, first + c);
            for (size_t k = 0; k < m_levels.size(); ++k)
                reach[n - line0][c] += offsets[k * columns + c] = grown(m_levels[k], split);
        }
        for (size_t leaf = 0; leaf < size_t(1) << m_levels.size(); ++leaf) {
            for (int c = 0; c < columns; ++c) {
                double y      = n * m_cell;
                bool   exists = true;
                for (size_t k = 0; k < m_levels.size(); ++k) {
                    const double offset = offsets[k * columns + c];
                    const bool   up     = leaf >> k & 1;
                    y += up ? offset : -offset;
                    exists &= !up || offset > 0.;
                }
                if (exists)
                    line.append(Point::new_scale((first + c) * Column, y));
                else
                    emit(line);
            }
            emit(line);
        }
    }

    const double pitch = 2. / std::sqrt(3.) * m_cell, touch = 0.55 * m_spacing;
    for (int n = line0; n < line1; ++n) {
        const double        from = first * Column, to = last * Column;
        std::vector<double> xs;
        for (int c = 0; c < columns; ++c)
            xs.push_back((first + c) * Column);
        const double shift = n & 1 ? 0.5 * pitch : 0.;
        for (int k = int(std::floor((from - shift) / (0.5 * pitch))); k <= int(std::ceil((to - shift) / (0.5 * pitch))); ++k)
            if (const double x = shift + 0.5 * k * pitch; x > from && x < to)
                xs.push_back(x);
        std::sort(xs.begin(), xs.end());
        auto at = [&](const std::vector<double> &values, double x) {
            const double c = std::clamp(x / Column - first, 0., columns - 1.);
            const int    i = std::min(int(c), columns - 2);
            return values[i] + (c - i) * (values[i + 1] - values[i]);
        };
        for (double x : xs) {
            const double lower = n * m_cell + at(reach[n - line0], x) + touch;
            const double upper = (n + 1) * m_cell - at(reach[n - line0 + 1], x) - touch;
            const double phase = (x - shift) / pitch - std::floor((x - shift) / pitch);
            const double wave  = 2. * std::abs(2. * phase - 1.) - 1.;
            line.append(Point::new_scale(x, 0.5 * (lower + upper) + wave * std::max(0., 0.5 * (upper - lower))));
        }
        emit(line);
    }
    return out;
}

void Filler::_fill_surface_single(
    const FillParams              &params,
    unsigned int                   thickness_layers,
    const std::pair<float, Point> &direction,
    ExPolygon                      expolygon,
    Polylines                     &polylines_out)
{
    if (field == nullptr)
        return;
    Polylines lines = field->lines(this->z, expolygon);
    multiline_fill(lines, params, float(this->spacing));
    lines = intersection_pl(lines, expolygon);
    chain_or_connect_infill(std::move(lines), expolygon, polylines_out, this->spacing, params);
}

}
