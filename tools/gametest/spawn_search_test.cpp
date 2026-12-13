#include <cassert>
#include <cmath>

#include "../../native/src/spawn_search.h"

using coop::land::spawn_search::Find;

int main() {
    constexpr double grid = 16.0;
    constexpr int maxRing = 16;

    // An already-free point costs one predicate call and is not moved.
    {
        int calls = 0;
        double x = 100, y = 100;
        const bool found = Find(100, 100, grid, maxRing, [&](double, double) {
            ++calls;
            return true;
        }, &x, &y);
        assert(found && calls == 1 && x == 100 && y == 100);
    }

    // The first ring remains exhaustive and still finds the nearest available cell.
    {
        int calls = 0;
        double x = 100, y = 100;
        const bool found = Find(100, 100, grid, maxRing, [&](double px, double py) {
            ++calls;
            return calls > 1 && px == 88 && py == 88;
        }, &x, &y);
        assert(found && x == 88 && y == 88 && calls == 2);
    }

    // An outer-ring sample reaches the full search radius without scanning every cell on the ring.
    {
        int calls = 0;
        double x = 0, y = 0;
        const bool found = Find(0, 0, grid, maxRing, [&](double px, double py) {
            ++calls;
            return px == -248 && py == -248;  // ring 16's first evenly spaced sample around snapped centre (8, 8)
        }, &x, &y);
        assert(found && x == -248 && y == -248);
        assert(calls <= 137);
    }

    // Worst case is strictly bounded: original point + rings 1-2 + eight samples in rings 3-16.
    {
        int calls = 0;
        double x = 12, y = 34;
        const bool found = Find(12, 34, grid, maxRing, [&](double, double) {
            ++calls;
            return false;
        }, &x, &y);
        assert(!found && calls == 137 && x == 12 && y == 34);
    }

    // Callers cannot accidentally raise the per-frame work budget by asking for more than 16 rings.
    {
        int calls = 0;
        double x = 12, y = 34;
        const bool found = Find(12, 34, grid, 100, [&](double, double) {
            ++calls;
            return false;
        }, &x, &y);
        assert(!found && calls == 137 && x == 12 && y == 34);
    }
}
