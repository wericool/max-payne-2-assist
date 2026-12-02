#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace Silhouette {
struct Point { float x, y; };
struct Segment { Point a, b; };
constexpr int maxVertices = 256, maxParts = 128;
struct Hull {
    std::array<Point, 2 * maxVertices> points;
    int count;
    float left, right, top, bottom;
};

inline double side(Point a, Point b, Point p) {
    return double(b.x - a.x) * (p.y - a.y) - double(b.y - a.y) * (p.x - a.x);
}

// Each hit volume is convex, so its projected vertices suffice for its silhouette.
inline bool makeHull(Point* points, int count, Hull& hull) {
    if (count < 3 || count > maxVertices) return false;
    std::sort(points, points + count, [](Point a, Point b) {
        return a.x == b.x ? a.y < b.y : a.x < b.x;
    });
    hull.left = points[0].x;
    hull.right = points[count - 1].x;
    if (hull.right <= 0 || hull.left >= 1) return false;
    int size = 0;
    const auto append = [&](Point p, int minimum) {
        while (size >= minimum && side(hull.points[size - 2], hull.points[size - 1], p) <= 0) --size;
        hull.points[size++] = p;
    };
    for (int i = 0; i < count; ++i) append(points[i], 2);
    const int minimum = size + 1;
    for (int i = count - 2; i >= 0; --i) append(points[i], minimum);
    hull.count = size - 1; // Last point repeats the first.
    if (hull.count < 3) return false;
    hull.top = hull.bottom = hull.points[0].y;
    for (int i = 1; i < hull.count; ++i) {
        hull.top = (std::min)(hull.top, hull.points[i].y);
        hull.bottom = (std::max)(hull.bottom, hull.points[i].y);
    }
    return hull.top < 1 && hull.bottom > 0;
}

struct Interval { double start, end; };

// Clip an edge against the interior of a second convex polygon.
inline bool coveredInterval(Segment edge, const Hull& other, bool keepCoincident, Interval& out) {
    if ((std::max)(edge.a.x, edge.b.x) < other.left || (std::min)(edge.a.x, edge.b.x) > other.right ||
        (std::max)(edge.a.y, edge.b.y) < other.top || (std::min)(edge.a.y, edge.b.y) > other.bottom) return false;
    out = {0, 1};
    for (int i = 0; i < other.count; ++i) {
        const Point a = other.points[i], b = other.points[i + 1];
        double from = side(a, b, edge.a), to = side(a, b, edge.b);
        const double tolerance = 1e-8 * (std::abs(b.x - a.x) + std::abs(b.y - a.y));
        if (std::abs(from) <= tolerance) from = 0;
        if (std::abs(to) <= tolerance) to = 0;
        if (from < 0 && to < 0) return false;
        if (from == 0 && to == 0) {
            // Same-facing boundaries need one copy. Opposite-facing boundaries are internal.
            if (keepCoincident && (edge.b.x - edge.a.x) * (b.x - a.x) +
                                  (edge.b.y - edge.a.y) * (b.y - a.y) > 0) return false;
        } else if (from < 0) {
            out.start = (std::max)(out.start, from / (from - to));
        } else if (to < 0) {
            out.end = (std::min)(out.end, from / (from - to));
        }
        if (out.start >= out.end) return false;
    }
    return true;
}

template<class Emit>
void exterior(const std::array<Hull, maxParts>& parts, int count, Emit emit) {
    std::array<Interval, maxParts> covered;
    for (int part = 0; part < count; ++part) {
        const auto& hull = parts[part];
        for (int i = 0; i < hull.count; ++i) {
            const Segment edge{hull.points[i], hull.points[i + 1]};
            int n = 0;
            for (int other = 0; other < count; ++other) {
                if (other != part && coveredInterval(edge, parts[other], part < other, covered[n])) ++n;
            }
            std::sort(covered.begin(), covered.begin() + n,
                      [](Interval a, Interval b) { return a.start < b.start; });
            const auto pointAt = [&](double t) -> Point {
                return {edge.a.x + float(t) * (edge.b.x - edge.a.x),
                        edge.a.y + float(t) * (edge.b.y - edge.a.y)};
            };
            double cursor = 0;
            for (int j = 0; j < n; ++j) {
                if (cursor < covered[j].start) emit(Segment{pointAt(cursor), pointAt(covered[j].start)});
                cursor = (std::max)(cursor, covered[j].end);
            }
            if (cursor < 1) emit(Segment{pointAt(cursor), edge.b});
        }
    }
}
}
