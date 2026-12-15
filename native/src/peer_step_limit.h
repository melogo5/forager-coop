#pragma once

#include <cstdint>
#include <map>

namespace coop::peer_step_limit {

// Allow the first request, then at most one request per peer for each interval of game steps.
// Unsigned subtraction intentionally handles the step counter wrapping around.
inline bool Allow(std::map<uint8_t, unsigned>& lastAccepted, uint8_t peer, unsigned step, unsigned interval) {
    const auto previous = lastAccepted.find(peer);
    if (previous != lastAccepted.end() && step - previous->second < interval) return false;
    lastAccepted[peer] = step;
    return true;
}

}  // namespace coop::peer_step_limit
