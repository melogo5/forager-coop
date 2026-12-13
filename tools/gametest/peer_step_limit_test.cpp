#include <cassert>
#include <cstdint>
#include <map>

#include "../../native/src/peer_step_limit.h"

int main() {
    std::map<uint8_t, unsigned> accepted;
    using coop::peer_step_limit::Allow;

    assert(Allow(accepted, 1, 100, 300));       // first request
    assert(!Allow(accepted, 1, 101, 300));      // immediate spam is blocked
    assert(!Allow(accepted, 1, 399, 300));     // interval is exclusive until 300 steps elapsed
    assert(Allow(accepted, 1, 400, 300));      // exact five-second boundary is allowed
    assert(Allow(accepted, 2, 101, 300));      // other guests have independent cooldowns
    assert(!Allow(accepted, 1, 401, 300));
    assert(Allow(accepted, 1, 700, 300));

    // Unsigned step arithmetic remains valid across wraparound.
    accepted.clear();
    assert(Allow(accepted, 3, 0xFFFFFFF0u, 32));
    assert(!Allow(accepted, 3, 0x00000001u, 32));
    assert(Allow(accepted, 3, 0x00000010u, 32));
}
