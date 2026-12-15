#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace coop::land::spawn_search {

// Exhaustive checks for the first two rings preserve the exact nearest-cell behavior around a blocked spawn.
// Further out, eight evenly spaced samples per square ring bound collision work while still searching the full
// 256 px radius. Including the original point, Find() calls its predicate no more than 137 times.
template <class IsFree>
bool Find(double originalX, double originalY, double grid, int maxRing, IsFree&& isFree, double* outX, double* outY) {
    if (outX == nullptr || outY == nullptr || grid <= 0 || maxRing < 0) return false;
    maxRing = (std::min)(maxRing, 16);  // the production search radius is capped at 256 px
    *outX = originalX;
    *outY = originalY;
    if (isFree(originalX, originalY)) return true;

    const auto snap = [grid](double value) {
        return grid / 2 + grid * std::floor((value - grid / 2) / grid + 0.5);
    };
    const double centreX = snap(originalX), centreY = snap(originalY);
    const auto tryCell = [&](int dx, int dy) {
        const double px = centreX + dx * grid;
        const double py = centreY + dy * grid;
        if (!isFree(px, py)) return false;
        *outX = px;
        *outY = py;
        return true;
    };

    for (int ring = 1; ring <= maxRing; ++ring) {
        if (ring <= 2) {
            for (int dy = -ring; dy <= ring; ++dy) {
                for (int dx = -ring; dx <= ring; ++dx) {
                    if ((std::max)(std::abs(dx), std::abs(dy)) == ring && tryCell(dx, dy)) return true;
                }
            }
            continue;
        }

        // Walk the square perimeter at eight evenly spaced positions. Map each sample to one of its four edges.
        const int perimeter = 8 * ring;
        for (int sample = 0; sample < 8; ++sample) {
            int index = sample * perimeter / 8;
            int dx = 0, dy = 0;
            const int top = 2 * ring + 1;
            const int side = 2 * ring;
            if (index < top) {
                dx = -ring + index;
                dy = -ring;
            } else if ((index -= top) < side) {
                dx = ring;
                dy = -ring + 1 + index;
            } else if ((index -= side) < side) {
                dx = ring - 1 - index;
                dy = ring;
            } else {
                index -= side;
                dx = -ring;
                dy = ring - 1 - index;
            }
            if (tryCell(dx, dy)) return true;
        }
    }
    return false;
}

}  // namespace coop::land::spawn_search
