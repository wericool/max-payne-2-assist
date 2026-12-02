#include "../src/silhouette.hpp"
#include <cassert>

namespace {
using namespace Silhouette;
std::array<Hull, maxParts> parts;

void rectangle(int index, float x1, float y1, float x2, float y2) {
    Point points[] = {{x1, y1}, {x2, y2}, {x1, y2}, {x2, y1}, {x1, y1}};
    assert(makeHull(points, 5, parts[index]));
}

void expectPerimeter(int count, double expected) {
    double length = 0;
    exterior(parts, count, [&](Segment edge) {
        length += std::hypot(edge.b.x - edge.a.x, edge.b.y - edge.a.y);
    });
    assert(std::abs(length - expected) < 1e-5);
}
}

int main() {
    rectangle(0, .1f, .1f, .5f, .5f);
    expectPerimeter(1, 1.6);
    rectangle(1, .2f, .2f, .4f, .4f);
    expectPerimeter(2, 1.6); // One limb is entirely behind another.
    parts[1] = parts[0];
    expectPerimeter(2, 1.6); // Coincident edges are drawn once.
    rectangle(1, .5f, .1f, .9f, .5f);
    expectPerimeter(2, 2.4); // Touching volumes have no internal seam.
    rectangle(1, .3f, .1f, .7f, .5f);
    expectPerimeter(2, 2.0); // Partially coincident edges.
    rectangle(1, .3f, .3f, .7f, .7f);
    expectPerimeter(2, 2.4); // The concave corners survive.
    rectangle(1, .6f, .6f, .8f, .8f);
    expectPerimeter(2, 2.4); // The space between separate limbs stays open.
    rectangle(0, .4f, .1f, .6f, .9f);
    rectangle(1, .2f, .2f, .8f, .3f);
    rectangle(2, .2f, .6f, .8f, .7f);
    expectPerimeter(3, 3.6); // Two disjoint covered intervals on the same edge.
}
