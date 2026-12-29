#ifndef slic3r_Geometry_VoronoiSketch_hpp_
#define slic3r_Geometry_VoronoiSketch_hpp_

#include <cmath>
#include <cstdint>

namespace Slic3r::Geometry {

struct SweepSite
{
    int32_t x, y, dx, dy;
    int32_t arc_x, arc_y;
    double  normal_x, normal_y, inverse_length;
    double  slope[2];
};

struct Sketch { double lower_x, x, y, error; };

inline SweepSite sweep_site(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    SweepSite out{ x0, y0, x1 - x0, y1 - y0, x1 - x0, y1 - y0, 0., 0., 0., { 0., 0. } };
    if (out.dx == 0 && out.dy == 0)
        return out;
    const double a = double(x1) - double(x0), b = double(y1) - double(y0), length = std::sqrt(a * a + b * b);
    out.inverse_length = 1. / length;
    out.normal_x       = b * out.inverse_length;
    out.normal_y       = -a * out.inverse_length;
    if (out.dx == 0) {
        out.arc_y    = 1;
        out.slope[0] = out.slope[1] = 0.5;
    } else {
        out.slope[0] = b >= 0. ? 1. / (b + length) : (length - b) / (a * a);
        out.slope[1] = b <= 0. ? -1. / (length - b) : -(length + b) / (a * a);
    }
    return out;
}

inline double side_distance(const SweepSite &line, int64_t x, int64_t y, double direction)
{
    return direction * line.inverse_length * double(int64_t(line.dy) * (x - line.x) - int64_t(line.dx) * (y - line.y));
}

constexpr double sketch_slack = 160. / double(uint64_t(1) << 53);

inline bool sketch_point_and_two_segments(const SweepSite &point, const SweepSite &line1, double side1, const SweepSite &line2, double side2, bool point_in_middle, Sketch &out)
{
    const double h1 = side_distance(line1, point.x, point.y, side1), h2 = side_distance(line2, point.x, point.y, side2);
    if (!(h1 >= 0. && h2 >= 0.))
        return false;
    const double n1x = side1 * line1.normal_x, n1y = side1 * line1.normal_y, n2x = side2 * line2.normal_x, n2y = side2 * line2.normal_y;
    const double turn = side1 * side2 * line1.inverse_length * line2.inverse_length * double(int64_t(line1.dx) * line2.dy - int64_t(line1.dy) * line2.dx);
    const double total = h1 + h2, product = h1 * h2;
    double       radius, x, y, inverse_turn;
    if (turn == 0.) {
        if (n1x * n2x + n1y * n2y > 0.)
            return false;
        radius             = 0.5 * total;
        const double along = point_in_middle ? std::sqrt(product) : -std::sqrt(product);
        x                  = (radius - h1) * n1x + along * n1y;
        y                  = (radius - h1) * n1y - along * n1x;
        inverse_turn       = 1.;
    } else {
        const double cosine = n1x * n2x + n1y * n2y;
        inverse_turn        = 1. / turn;
        double one_plus, inverse_one_minus;
        if (cosine > 0.) {
            one_plus          = 1. + cosine;
            inverse_one_minus = one_plus * inverse_turn * inverse_turn;
        } else {
            inverse_one_minus = 1. / (1. - cosine);
            one_plus          = turn * turn * inverse_one_minus;
        }
        const double root = std::sqrt(2. * product * one_plus);
        if (point_in_middle == (turn < 0.))
            radius = (total + root) * inverse_one_minus;
        else {
            const double difference = h1 - h2, sum = total + root;
            radius                  = sum == 0. ? 0. : (difference * difference * inverse_one_minus + 2. * product) / sum;
        }
        x = ((radius - h1) * n2y - (radius - h2) * n1y) * inverse_turn;
        y = ((radius - h2) * n1x - (radius - h1) * n2x) * inverse_turn;
    }
    const double spread = std::abs(inverse_turn);
    out.lower_x = double(point.x) + (x + radius);
    out.x       = double(point.x) + x;
    out.y       = double(point.y) + y;
    out.error   = sketch_slack * ((radius + total) * (1. + spread) * spread + std::abs(double(point.x)) + std::abs(double(point.y)));
    return true;
}

inline bool sketch_three_segments(const SweepSite &line1, double side1, const SweepSite &line2, double side2, const SweepSite &line3, double side3, Sketch &out)
{
    const int64_t ox = line2.x, oy = line2.y;
    const double  h1 = side_distance(line1, ox, oy, side1), h3 = side_distance(line3, ox, oy, side3);
    const double  n1x = side1 * line1.normal_x, n1y = side1 * line1.normal_y, n2x = side2 * line2.normal_x, n2y = side2 * line2.normal_y, n3x = side3 * line3.normal_x, n3y = side3 * line3.normal_y;
    const auto    turn = [](const SweepSite &a, double side_a, const SweepSite &b, double side_b) {
        return side_a * side_b * a.inverse_length * b.inverse_length * double(int64_t(a.dx) * b.dy - int64_t(a.dy) * b.dx);
    };
    const double d12 = turn(line1, side1, line2, side2), d23 = turn(line2, side2, line3, side3), d31 = turn(line3, side3, line1, side1);
    const double total = d12 + d23 + d31;
    if (total == 0.)
        return false;
    const double inverse = 1. / total;
    const double radius = (h1 * d23 + h3 * d12) * inverse;
    const double x = (h1 * (n3y - n2y) + h3 * (n2y - n1y)) * inverse, y = (h1 * (n2x - n3x) + h3 * (n1x - n2x)) * inverse;
    out.lower_x = double(ox) + (x + radius);
    out.x       = double(ox) + x;
    out.y       = double(oy) + y;
    out.error   = sketch_slack * ((std::abs(h1) + std::abs(h3) + std::abs(x) + std::abs(y) + std::abs(radius)) * std::abs(inverse) + std::abs(double(ox)) + std::abs(double(oy)));
    return true;
}

inline bool sketch_two_points_and_segment(const SweepSite &point1, const SweepSite &point2, const SweepSite &line, double side, bool segment_in_middle, Sketch &out)
{
    const double h1 = side_distance(line, point1.x, point1.y, side), h2 = side_distance(line, point2.x, point2.y, side);
    if (!(h1 >= 0. && h2 >= 0.))
        return false;
    const int64_t qx = int64_t(point2.x) - point1.x, qy = int64_t(point2.y) - point1.y;
    const double  dqx = double(qx), dqy = double(qy);
    const double  g = side * line.inverse_length * double(-(int64_t(line.dx) * qx + int64_t(line.dy) * qy));
    const double  difference = side * line.inverse_length * double(int64_t(line.dy) * qx - int64_t(line.dx) * qy);
    const double  total = h1 + h2, root = 2. * std::sqrt(h1 * h2), length = std::sqrt(dqx * dqx + dqy * dqy);
    const double  a = g * total, b = segment_in_middle ? root * length : -root * length;
    double        t, t_error;
    if ((a >= 0.) == (b >= 0.)) {
        const double square = 2. * difference * difference;
        if (square == 0.)
            return false;
        t       = (a + b) / square;
        t_error = std::abs(t);
    } else {
        const double inverse = 0.5 / (a - b), size = std::abs(g) + root;
        t       = (std::abs(g) - root) * size * inverse;
        t_error = size * size * std::abs(inverse) + std::abs(t);
    }
    const double radius = 0.5 * total + t * g;
    out.lower_x = double(point1.x) + (0.5 * dqx - t * dqy + radius);
    out.x       = double(point1.x) + (0.5 * dqx - t * dqy);
    out.y       = double(point1.y) + (0.5 * dqy + t * dqx);
    out.error   = sketch_slack * (t_error * (length + std::abs(g)) + total + length + std::abs(double(point1.x)) + std::abs(double(point1.y)));
    return true;
}

inline double origin_distance(const SweepSite &line)
{
    return line.inverse_length * std::abs(double(int64_t(line.dx) * line.y - int64_t(line.dy) * line.x));
}

inline bool vague_point_and_two_segments(const SweepSite &point, const SweepSite &line1, double side1, const SweepSite &line2, double side2, bool at_corner, double x, double y, double lower_x)
{
    const double turn = line1.inverse_length * line2.inverse_length * std::abs(double(int64_t(line1.dx) * line2.dy - int64_t(line1.dy) * line2.dx));
    const double cosine = side1 * side2 * (line1.normal_x * line2.normal_x + line1.normal_y * line2.normal_y);
    const double opening = cosine > 0. ? turn * turn / (1. + cosine) : 1. - cosine;
    const double x1 = std::abs(line1.normal_x), y1 = std::abs(line1.normal_y), x2 = std::abs(line2.normal_x), y2 = std::abs(line2.normal_y);
    const double q1 = origin_distance(line1), q2 = origin_distance(line2), px = double(point.x), py = double(point.y);
    const double corner_x = (y2 * q1 + y1 * q2) / turn, corner_y = (x1 * q2 + x2 * q1) / turn;
    const double along = corner_x * (y1 + y2) + corner_y * (x1 + x2) + std::abs(line1.normal_x * py - line1.normal_y * px) + std::abs(line2.normal_x * py - line2.normal_y * px);
    const double travel = along / (opening * opening), slack = 1e-9 * (travel + corner_x + corner_y);
    const auto   vague = [slack](double terms, double value) { return terms > 2.15 * std::abs(value) + slack; };
    const bool   vague_x = vague(travel * (y1 + y2) + corner_x, x), vague_y = vague(travel * (x1 + x2) + corner_y, y), vague_lower = vague(travel * (y1 + y2 + turn) + corner_x, lower_x);
    return at_corner ? vague_x || vague_y || vague_lower : vague_x && vague_y && vague_lower;
}

inline bool vague_three_segments(const SweepSite &line1, double side1, const SweepSite &line2, double side2, const SweepSite &line3, double side3, double x, double y, double lower_x)
{
    const auto   turn = [](const SweepSite &a, double side_a, const SweepSite &b, double side_b) {
        return side_a * side_b * a.inverse_length * b.inverse_length * double(int64_t(a.dx) * b.dy - int64_t(a.dy) * b.dx);
    };
    const double d12 = turn(line1, side1, line2, side2), d23 = turn(line2, side2, line3, side3), d31 = turn(line3, side3, line1, side1);
    const double q1 = origin_distance(line1), q2 = origin_distance(line2), q3 = origin_distance(line3);
    const double turns = std::abs(d12) + std::abs(d23) + std::abs(d31), cutoff = 62. * std::abs(d12 + d23 + d31) - (5. - 1e-9) * turns;
    const double sum_x = std::abs(line1.normal_y) * (q2 + q3) + std::abs(line2.normal_y) * (q1 + q3) + std::abs(line3.normal_y) * (q1 + q2);
    const double sum_y = std::abs(line1.normal_x) * (q2 + q3) + std::abs(line2.normal_x) * (q1 + q3) + std::abs(line3.normal_x) * (q1 + q2);
    const double sum_r = std::abs(d12) * q3 + std::abs(d23) * q1 + std::abs(d31) * q2, slack = 1e-9 * (sum_x + sum_y + sum_r + 1.);
    return 6. * sum_x > std::abs(x) * cutoff + slack && 6. * sum_y > std::abs(y) * cutoff + slack && 7. * sum_x + 5. * sum_r > std::abs(lower_x) * cutoff + slack;
}

}

#endif
